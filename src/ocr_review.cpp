#include "ocr_review.h"
#include "ocr_table.h"
#include "i18n.h"
#include "options.h"
#include "redaction.h"
#include "resource.h"

#include <commctrl.h>
#include <algorithm>

namespace {
struct Review {
    HWND window = nullptr;
    const Appearance& appearance;
    DialogTheme theme;
    std::shared_ptr<const Image> source;
    Image thumbnail;
    std::vector<OcrLanguage> languages;
    std::vector<SensitiveFragment> findings;
    std::wstring requested;
    OcrReviewOutcome outcome;
    HANDLE worker = nullptr, cancel = nullptr;
    bool redaction = false, updatingChecklist = false, exporting = false;
    std::vector<OcrWord> words;
    bool returnRedactions = false;

    void status(const wchar_t* message) const {
        SetDlgItemTextW(window, IDC_OCR_STATUS, Tr(message));
    }

    void enabled(int id, bool value) const { EnableWindow(GetDlgItem(window, id), value); }

    HWND checklist() const { return GetDlgItem(window, IDC_OCR_FRAGMENTS); }

    std::vector<RECT> selectedRects() const {
        std::vector<RECT> selected;
        for (std::size_t i = 0; i < findings.size(); ++i)
            if (ListView_GetCheckState(checklist(), int(i))) selected.push_back(findings[i].bounds);
        return selected;
    }

    void refreshActions() const {
        const bool ready = !worker && !exporting;
        const bool selected = redaction && outcome.status == ERROR_SUCCESS && !selectedRects().empty();
        enabled(IDC_OCR_AGAIN, ready && !languages.empty());
        enabled(IDC_OCR_LANGUAGE, ready && !languages.empty());
        enabled(IDC_OCR_SWITCH, ready && !returnRedactions && (redaction || outcome.status == ERROR_SUCCESS));
        enabled(IDOK, ready && (redaction ? selected : GetWindowTextLengthW(GetDlgItem(window, IDC_OCR_TEXT)) > 0));
        enabled(IDC_OCR_SAVE, ready && selected);
        enabled(IDC_OCR_JOIN, ready && GetWindowTextLengthW(GetDlgItem(window, IDC_OCR_TEXT)) > 0);
        enabled(IDC_OCR_TABLE, ready && outcome.status == ERROR_SUCCESS && !words.empty());
        enabled(IDC_OCR_FRAGMENTS, ready);
        enabled(IDC_OCR_TEXT, ready);
    }

    void updateMode() {
        for (int id : {IDC_OCR_TEXT_LABEL, IDC_OCR_TEXT, IDC_OCR_JOIN, IDC_OCR_TABLE})
            ShowWindow(GetDlgItem(window, id), redaction ? SW_HIDE : SW_SHOW);
        for (int id : {IDC_OCR_PREVIEW, IDC_OCR_FRAGMENTS, IDC_OCR_HINT, IDC_OCR_SAVE})
            ShowWindow(GetDlgItem(window, id), redaction ? SW_SHOW : SW_HIDE);
        if (returnRedactions) {
            ShowWindow(GetDlgItem(window, IDC_OCR_SAVE), SW_HIDE);
            ShowWindow(GetDlgItem(window, IDC_OCR_SWITCH), SW_HIDE);
        }
        SetDlgItemTextW(window, IDOK, Tr(returnRedactions ? L"Cover selected" : redaction ? L"Copy redacted image" : L"Copy text"));
        SetDlgItemTextW(window, IDC_OCR_SWITCH, Tr(redaction ? L"Back to text" : L"Review sensitive data…"));
        if (redaction && !thumbnail) {
            RECT preview{};
            GetClientRect(GetDlgItem(window, IDC_OCR_PREVIEW), &preview);
            const double fit = std::min({1.0, double(Width(preview)) / source->width, double(Height(preview)) / source->height});
            thumbnail = ResizeImage(*source, std::max(1, int(source->width * fit)), std::max(1, int(source->height * fit)));
        }
        refreshActions();
        InvalidateRect(GetDlgItem(window, IDC_OCR_PREVIEW), nullptr, FALSE);
    }

    void closeWorker(bool stop) {
        if (!worker) return;
        if (stop) SetEvent(cancel);
        WaitForSingleObject(worker, INFINITE);
        CloseHandle(worker);
        CloseHandle(cancel);
        worker = cancel = nullptr;
        if (stop) {
            MSG message{};
            while (PeekMessageW(&message, window, OcrCompleteMessage, OcrCompleteMessage, PM_REMOVE))
                delete reinterpret_cast<OcrResult*>(message.lParam);
        }
    }

    void run(const std::wstring& language) {
        if (worker || exporting) return;
        requested = language;
        cancel = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (cancel) worker = StartOcr(window, source, cancel, requested);
        if (worker) {
            status(L"Recognizing text…");
        } else {
            if (cancel) CloseHandle(cancel);
            cancel = nullptr;
            outcome.status = ERROR_GEN_FAILURE;
            status(L"Could not start text recognition.");
        }
        refreshActions();
    }

    void fillLanguages() const {
        SendDlgItemMessageW(window, IDC_OCR_LANGUAGE, CB_RESETCONTENT, 0, 0);
        SendDlgItemMessageW(window, IDC_OCR_LANGUAGE, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(L"Automatic (Windows)")));
        int selection = 0;
        for (std::size_t i = 0; i < languages.size(); ++i) {
            const auto& language = languages[i];
            const auto label = language.name.empty() ? language.tag : language.name + L" (" + language.tag + L")";
            SendDlgItemMessageW(window, IDC_OCR_LANGUAGE, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
            if (language.tag == requested) selection = int(i + 1);
        }
        SendDlgItemMessageW(window, IDC_OCR_LANGUAGE, CB_SETCURSEL, selection, 0);
    }

    void receive(OcrResult result) {
        closeWorker(false);
        outcome.status = result.status;
        words.clear();
        if (!result.languages.empty() || result.status == ERROR_RESOURCE_LANG_NOT_FOUND)
            languages = std::move(result.languages);
        fillLanguages();

        if (result.status == ERROR_SUCCESS) {
            outcome.language = requested;
            const auto& tag = result.recognizedLanguage;
            const auto language = std::find_if(languages.begin(), languages.end(), [&](const auto& entry) { return entry.tag == tag; });
            const auto actual = language != languages.end() && !language->name.empty() ? language->name : tag;
            const auto message = result.text.empty() ? std::wstring(Tr(L"No text was recognized."))
                : std::wstring(Tr(L"Recognized language")) + L" · " + actual;
            SetDlgItemTextW(window, IDC_OCR_STATUS, message.c_str());
            SetDlgItemTextW(window, IDC_OCR_TEXT, result.text.c_str());
            findings = FindSensitiveFragments(result.words, source->bounds());
            words = std::move(result.words);
            fillChecklist();
        } else if (result.status == ERROR_RESOURCE_LANG_NOT_FOUND) {
            status(languages.empty() ? L"Install an OCR language pack in Windows settings."
                                     : L"This OCR language is unavailable. Choose an installed language and try again.");
        } else {
            status(L"Windows OCR failed. Check that an OCR language pack is installed.");
        }
        updateMode();
    }

    void fillChecklist() {
        updatingChecklist = true;
        ListView_DeleteAllItems(checklist());
        constexpr const wchar_t* kinds[]{L"Email", L"Phone number", L"IPv4 address"};
        for (std::size_t i = 0; i < findings.size(); ++i) {
            const auto& item = findings[i];
            auto label = std::wstring(Tr(kinds[static_cast<int>(item.kind)])) + L" · " + item.text;
            LVITEMW row{};
            row.mask = LVIF_TEXT;
            row.iItem = int(i);
            row.pszText = label.data();
            ListView_InsertItem(checklist(), &row);
        }
        if (!findings.empty())
            ListView_SetItemState(checklist(), 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        SetDlgItemTextW(window, IDC_OCR_HINT, Tr(findings.empty()
            ? L"No likely email addresses, phone numbers or IPv4 addresses were found."
            : L"Check each item you want to cover. Review the image for data OCR may have missed."));
        updatingChecklist = false;
    }

    void paintPreview(const DRAWITEMSTRUCT& item) const {
        FillRect(item.hDC, &item.rcItem, theme.brush() ? theme.brush() : GetSysColorBrush(COLOR_WINDOW));
        if (!thumbnail) return;
        const int left = item.rcItem.left + (Width(item.rcItem) - thumbnail.width) / 2;
        const int top = item.rcItem.top + (Height(item.rcItem) - thumbnail.height) / 2;
        BitBlt(item.hDC, left, top, thumbnail.width, thumbnail.height, thumbnail.dc, 0, 0, SRCCOPY);
        const auto mark = [&](RECT box) {
            RECT screen{left + MulDiv(box.left, thumbnail.width, source->width),
                        top + MulDiv(box.top, thumbnail.height, source->height),
                        left + MulDiv(box.right, thumbnail.width, source->width),
                        top + MulDiv(box.bottom, thumbnail.height, source->height)};
            screen.right = std::max(screen.right, screen.left + 1);
            screen.bottom = std::max(screen.bottom, screen.top + 1);
            return screen;
        };
        for (const auto& box : selectedRects()) {
            const RECT area = mark(box);
            FillRect(item.hDC, &area, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        }
        const int index = ListView_GetNextItem(checklist(), -1, LVNI_SELECTED);
        if (index >= 0 && std::size_t(index) < findings.size()) {
            const RECT area = mark(findings[index].bounds);
            auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
            SetDCBrushColor(item.hDC, UsePalette(appearance).accent);
            FrameRect(item.hDC, &area, brush);
        }
    }

    void copyText(bool join) const {
        const auto edit = GetDlgItem(window, IDC_OCR_TEXT);
        std::wstring text(GetWindowTextLengthW(edit) + 1, L'\0');
        text.resize(GetWindowTextW(edit, text.data(), int(text.size())));
        if (text.empty()) return;
        if (!join) {
            status(CopyText(window, text) ? L"Recognized text copied to the clipboard." : L"Could not copy the recognized text.");
            return;
        }
        std::wstring paragraph;
        bool newLine = false;
        for (wchar_t character : text) {
            if (character == L'\r' || character == L'\n') { newLine = true; continue; }
            if (newLine && !paragraph.empty() && paragraph.back() != L' ' && character != L' ')
                paragraph += L' ';
            newLine = false;
            paragraph += character;
        }
        SendMessageW(edit, EM_SETSEL, 0, -1);
        SendMessageW(edit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(paragraph.c_str()));
    }

    void writeRedacted(bool save) {
        const auto rectangles = selectedRects();
        if (rectangles.empty() || exporting || worker || outcome.status != ERROR_SUCCESS) return;
        if (returnRedactions) {
            outcome.redactions = rectangles;
            EndDialog(window, IDOK);
            return;
        }
        exporting = true;
        refreshActions();
        std::wstring path;
        if (save) path = PickPath(window, true, L"PNG (*.png)\0*.png\0", L"png");
        if (IsWindow(window) && (!save || !path.empty())) {
            auto image = FlattenRedactions(*source, rectangles);
            const bool success = image && (save ? SaveImageAs(image, path, {}) : CopyImage(window, image));
            if (success) status(save ? L"Redacted PNG saved." : L"Redacted image copied.");
            else status(save ? L"Could not save the redacted PNG." : L"Could not copy the redacted image.");
        }
        exporting = false;
        if (IsWindow(window)) refreshActions();
    }
};

INT_PTR CALLBACK ReviewProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* state = reinterpret_cast<Review*>(GetWindowLongPtrW(window, DWLP_USER));
    if (message == WM_INITDIALOG) {
        state = reinterpret_cast<Review*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        state->window = window;
        SetWindowTextW(window, Tr(L"OCR · Vyriz"));
        const std::pair<int, const wchar_t*> labels[]{
            {IDC_OCR_LANG_LABEL, L"OCR language"}, {IDC_OCR_AGAIN, L"Recognize again"}, {IDC_OCR_JOIN, L"Join lines"},
            {IDC_OCR_TEXT_LABEL, L"Recognized text"}, {IDC_OCR_TABLE, L"Extract table…"}, {IDC_OCR_SAVE, L"Save redacted PNG…"}, {IDCANCEL, L"Close"},
        };
        for (const auto& item : labels) SetDlgItemTextW(window, item.first, Tr(item.second));
        ListView_SetExtendedListViewStyle(state->checklist(), LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_INFOTIP);
        RECT list{};
        GetClientRect(state->checklist(), &list);
        LVCOLUMNW column{};
        column.mask = LVCF_WIDTH;
        column.cx = std::max(1, Width(list) - GetSystemMetrics(SM_CXVSCROLL));
        ListView_InsertColumn(state->checklist(), 0, &column);
        state->theme.apply(window, state->appearance);
        if (state->theme.brush()) {
            const auto palette = UsePalette(state->appearance);
            ListView_SetBkColor(state->checklist(), palette.panel);
            ListView_SetTextBkColor(state->checklist(), palette.panel);
            ListView_SetTextColor(state->checklist(), palette.text);
        }
        state->fillLanguages();
        state->updateMode();
        state->run(state->outcome.language);
        return TRUE;
    }
    if (!state) return FALSE;
    switch (message) {
    case OcrCompleteMessage: {
        std::unique_ptr<OcrResult> result(reinterpret_cast<OcrResult*>(lparam));
        state->receive(std::move(*result));
        return TRUE;
    }
    case WM_NOTIFY:
        if (wparam == IDC_OCR_FRAGMENTS && !state->updatingChecklist &&
            reinterpret_cast<NMHDR*>(lparam)->code == LVN_ITEMCHANGED) {
            state->refreshActions();
            InvalidateRect(GetDlgItem(window, IDC_OCR_PREVIEW), nullptr, FALSE);
        }
        break;
    case WM_DRAWITEM:
        if (wparam == IDC_OCR_PREVIEW) {
            state->paintPreview(*reinterpret_cast<DRAWITEMSTRUCT*>(lparam));
            return TRUE;
        }
        break;
    case WM_COMMAND:
        switch (LOWORD(wparam)) {
        case IDC_OCR_AGAIN: {
            const auto selection = SendDlgItemMessageW(window, IDC_OCR_LANGUAGE, CB_GETCURSEL, 0, 0);
            state->run(selection > 0 && std::size_t(selection) <= state->languages.size()
                       ? state->languages[selection - 1].tag : L"");
            return TRUE;
        }
        case IDC_OCR_SWITCH:
            if (!state->worker && !state->exporting && !state->returnRedactions) {
                state->redaction = !state->redaction;
                state->updateMode();
            }
            return TRUE;
        case IDC_OCR_TEXT:
            if (HIWORD(wparam) == EN_CHANGE) state->refreshActions();
            return TRUE;
        case IDC_OCR_JOIN:
            if (!state->worker) state->copyText(true);
            return TRUE;
        case IDC_OCR_TABLE:
            if (!state->worker && !state->redaction && !state->exporting && state->outcome.status == ERROR_SUCCESS)
                ReviewOcrTable(window, state->appearance, state->words);
            return TRUE;
        case IDC_OCR_SAVE: state->writeRedacted(true); return TRUE;
        case IDOK:
            if (!state->worker && !state->exporting) {
                if (state->redaction) state->writeRedacted(false);
                else state->copyText(false);
            }
            return TRUE;
        case IDCANCEL: EndDialog(window, IDCANCEL); return TRUE;
        }
        break;
    case WM_CLOSE: EndDialog(window, IDCANCEL); return TRUE;
    case WM_DESTROY:
        state->closeWorker(true);
        break;
    }
    return state->theme.handle(window, message, wparam, lparam);
}
}

OcrReviewOutcome ShowOcrReview(HWND owner, const Appearance& appearance, Image image,
                               const std::wstring& language, bool reviewSensitiveData, bool returnRedactions) {
    Review state{nullptr, appearance, {}, std::make_shared<Image>(std::move(image)), {}, {}, {}, {},
                 {language, ERROR_CANCELLED, {}}, nullptr, nullptr, reviewSensitiveData, false, false, {}, returnRedactions};
    if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_OCR_REVIEW), owner, ReviewProc,
                        reinterpret_cast<LPARAM>(&state)) == -1) state.outcome.status = GetLastError();
    return std::move(state.outcome);
}
