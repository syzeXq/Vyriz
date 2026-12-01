#include "redaction.h"

#include <algorithm>

namespace {
struct Span { std::size_t from, to; RECT bounds; };

bool Digit(wchar_t value) { return value >= L'0' && value <= L'9'; }
bool Letter(wchar_t value) {
    return (value >= L'A' && value <= L'Z') || (value >= L'a' && value <= L'z');
}
bool WordChar(wchar_t value) { return Letter(value) || Digit(value) || value == L'_'; }
bool MailChar(wchar_t value) {
    return WordChar(value) || value == L'.' || value == L'%' || value == L'+' || value == L'-';
}

std::size_t EmailEnd(const std::wstring& text, std::size_t start) {
    auto at = start;
    while (at < text.size() && at - start < 65 && MailChar(text[at])) ++at;
    if (at == start || at - start > 64 || text[start] == L'.' || text[at - 1] == L'.') return start;
    while (at < text.size() && text[at] == L' ') ++at;
    if (at >= text.size() || text[at++] != L'@') return start;
    while (at < text.size() && text[at] == L' ') ++at;
    auto accepted = start;
    for (int label = 0; label < 9; ++label) {
        const auto from = at;
        bool letters = true;
        while (at < text.size() && (Letter(text[at]) || Digit(text[at]) || text[at] == L'-')) {
            letters &= Letter(text[at]);
            ++at;
        }
        const auto length = at - from;
        if (!length || length > 63 || text[from] == L'-' || text[at - 1] == L'-') break;
        if (label > 0 && letters && length >= 2 && length <= 24) accepted = at;
        while (at < text.size() && text[at] == L' ') ++at;
        if (at >= text.size() || text[at++] != L'.') break;
        // A final period followed by a new word is usually sentence punctuation.
        if (accepted != start && at < text.size() && text[at] == L' ') break;
        while (at < text.size() && text[at] == L' ') ++at;
    }
    return accepted;
}

std::size_t AddressEnd(const std::wstring& text, std::size_t start) {
    auto at = start;
    for (int part = 0; part < 4; ++part) {
        int value = 0, digits = 0;
        while (at < text.size() && Digit(text[at]) && digits < 4) {
            value = value * 10 + text[at++] - L'0';
            ++digits;
        }
        if (!digits || digits > 3 || value > 255) return start;
        if (part < 3 && (at == text.size() || text[at++] != L'.')) return start;
    }
    if (at < text.size() && (WordChar(text[at]) || (text[at] == L'.' && at + 1 < text.size() && Digit(text[at + 1]))))
        return start;
    return at;
}

std::size_t PhoneEnd(const std::wstring& text, std::size_t start) {
    if (text[start] != L'+' && text[start] != L'(' && !Digit(text[start])) return start;
    auto at = start + (text[start] == L'+' ? 1 : 0), lastDigit = start;
    int digits = 0;
    while (at < text.size() && at - start < 32) {
        const wchar_t value = text[at++];
        if (Digit(value)) { ++digits; lastDigit = at; }
        else if (value != L' ' && value != L'-' && value != L'.' && value != L'(' && value != L')') break;
    }
    if (digits < 7 || digits > 15 || (lastDigit < text.size() && WordChar(text[lastDigit]))) return start;
    return lastDigit;
}

void FindInLine(const std::wstring& text, const std::vector<Span>& spans, RECT imageBounds,
                std::vector<SensitiveFragment>& result) {
    for (std::size_t from = 0; from < text.size() && result.size() < 128; ++from) {
        const wchar_t ch = text[from];
        if (!WordChar(ch) && ch != L'+' && ch != L'(') continue;
        if (from && (WordChar(text[from - 1]) || (text[from - 1] == L'.' && Digit(ch)))) continue;
        DataKind kind = DataKind::Email;
        auto to = EmailEnd(text, from);
        if (to == from && Digit(ch)) {
            to = AddressEnd(text, from);
            kind = DataKind::IPv4;
        }
        if (to == from) {
            to = PhoneEnd(text, from);
            kind = DataKind::Phone;
        }
        if (to == from) continue;

        RECT bounds{};
        for (const auto& span : spans)
            if (span.from < to && from < span.to) UnionRect(&bounds, &bounds, &span.bounds);
        if (!IsRectEmpty(&bounds)) {
            InflateRect(&bounds, 2, 2);
            if (IntersectRect(&bounds, &bounds, &imageBounds))
                result.push_back({kind, bounds, text.substr(from, to - from)});
        }
        from = to - 1;
    }
}

}

std::vector<SensitiveFragment> FindSensitiveFragments(const std::vector<OcrWord>& words, RECT imageBounds) {
    std::vector<SensitiveFragment> result;
    std::wstring text;
    std::vector<Span> spans;
    unsigned line = 0;
    for (const auto& word : words) {
        if (!spans.empty() && (line != word.line || text.size() + word.text.size() > 4096)) {
            FindInLine(text, spans, imageBounds, result);
            if (result.size() >= 128) return result;
            spans.clear();
            text.clear();
        }
        line = word.line;
        if (!text.empty()) text += L' ';
        const auto start = text.size();
        text += word.text;
        spans.push_back({start, text.size(), word.bounds});
    }
    if (!spans.empty()) FindInLine(text, spans, imageBounds, result);
    return result;
}

Image FlattenRedactions(const Image& source, const std::vector<RECT>& confirmed) {
    if (confirmed.empty() || !source) return {};
    Image result = source.crop(source.bounds());
    if (!result) return {};
    GdiFlush();
    const RECT bounds = result.bounds();
    for (const auto& box : confirmed) {
        RECT safe{};
        if (!IntersectRect(&safe, &box, &bounds)) continue;
        for (int y = safe.top; y < safe.bottom; ++y)
            std::fill_n(result.pixels + std::size_t(y) * result.width + safe.left, Width(safe), 0u);
    }
    return result;
}
