#include "ocr_table.h"
#include "i18n.h"
#include "options.h"
#include "resource.h"

#include <algorithm>
#include <commctrl.h>
#include <cstdlib>

namespace {
constexpr std::size_t MaxWords = 6000, MaxRows = 200, MaxColumns = 32;

struct Cell {
    int left, right;
    std::wstring text;
    std::size_t column = 0;
};

struct Column {
    int left, right;
    std::size_t id;
};

int MidY(const OcrWord& word) { return word.bounds.top + (word.bounds.bottom - word.bounds.top) / 2; }

std::wstring ColumnName(int column) {
    if (column < 26) return std::wstring(1, wchar_t(L'A' + column));
    return std::wstring{L'A', wchar_t(L'A' + column - 26)};
}

struct TableDialog {
    const Appearance& appearance;
    OcrTable& table;
    DialogTheme theme;
    int row = 0, column = 0;
    bool updating = false;

    void select(HWND window, int selectedRow, int selectedColumn) {
        if (selectedRow < 0 || selectedColumn < 0 || std::size_t(selectedRow) >= table.size() ||
            std::size_t(selectedColumn) >= table.front().size()) return;
        row = selectedRow;
        column = selectedColumn;
        updating = true;
        SendDlgItemMessageW(window, IDC_TABLE_COLUMN, CB_SETCURSEL, column, 0);
        SetDlgItemTextW(window, IDC_TABLE_CELL, table[row][column].c_str());
        const auto grid = GetDlgItem(window, IDC_TABLE_GRID);
        ListView_SetItemState(grid, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(grid, row, FALSE);
        updating = false;
    }

    void fill(HWND window) {
        const auto grid = GetDlgItem(window, IDC_TABLE_GRID);
        updating = true;
        SendMessageW(grid, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(grid);
        while (ListView_DeleteColumn(grid, 0)) {}
        SendDlgItemMessageW(window, IDC_TABLE_COLUMN, CB_RESETCONTENT, 0, 0);
        ListView_SetExtendedListViewStyle(grid, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
        RECT bounds{};
        GetClientRect(grid, &bounds);
        const auto minimumWidth = MulDiv(96, GetDpiForWindow(window), 96);
        const auto width = std::max(minimumWidth, (Width(bounds) - 20) / int(table.front().size()));
        for (std::size_t i = 0; i < table.front().size(); ++i) {
            auto name = ColumnName(int(i));
            LVCOLUMNW columnInfo{};
            columnInfo.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
            columnInfo.pszText = name.data();
            columnInfo.cx = width;
            columnInfo.iSubItem = int(i);
            ListView_InsertColumn(grid, int(i), &columnInfo);
            SendDlgItemMessageW(window, IDC_TABLE_COLUMN, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
        }
        for (std::size_t i = 0; i < table.size(); ++i) {
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = int(i);
            item.pszText = table[i][0].data();
            ListView_InsertItem(grid, &item);
            for (std::size_t j = 1; j < table[i].size(); ++j)
                ListView_SetItemText(grid, int(i), int(j), table[i][j].data());
        }
        SendMessageW(grid, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(grid, nullptr, TRUE);
        theme.apply(window, appearance);
        if (theme.brush()) {
            const auto palette = UsePalette(appearance);
            ListView_SetBkColor(grid, palette.panel);
            ListView_SetTextBkColor(grid, palette.panel);
            ListView_SetTextColor(grid, palette.text);
        }
        select(window, row, column);
    }

    void structure(HWND window) {
        const auto menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING | (table.size() < MaxRows ? 0 : MF_GRAYED), 1, Tr(L"Insert row above"));
        AppendMenuW(menu, MF_STRING | (table.front().size() < MaxColumns ? 0 : MF_GRAYED), 2, Tr(L"Insert column to the left"));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (table.size() > 1 ? 0 : MF_GRAYED), 3, Tr(L"Delete selected row"));
        AppendMenuW(menu, MF_STRING | (table.front().size() > 1 ? 0 : MF_GRAYED), 4, Tr(L"Delete selected column"));
        RECT button{};
        GetWindowRect(GetDlgItem(window, IDC_TABLE_STRUCTURE), &button);
        const auto command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, button.left, button.bottom, 0, window, nullptr);
        DestroyMenu(menu);
        if (!command || !IsWindow(window)) return;
        switch (command) {
        case 1: {
            const auto width = table.front().size();
            table.insert(table.begin() + row, std::vector<std::wstring>(width));
            break;
        }
        case 2:
            for (auto& line : table) line.insert(line.begin() + column, std::wstring{});
            break;
        case 3:
            table.erase(table.begin() + row);
            row = std::min(row, int(table.size() - 1));
            break;
        case 4:
            for (auto& line : table) line.erase(line.begin() + column);
            column = std::min(column, int(table.front().size() - 1));
            break;
        }
        SetDlgItemTextW(window, IDC_TABLE_STATUS, L"");
        fill(window);
    }

    void change(HWND window) {
        const auto edit = GetDlgItem(window, IDC_TABLE_CELL);
        std::wstring text(GetWindowTextLengthW(edit) + 1, L'\0');
        text.resize(GetWindowTextW(edit, text.data(), int(text.size())));
        table[row][column] = std::move(text);
        ListView_SetItemText(GetDlgItem(window, IDC_TABLE_GRID), row, column, table[row][column].data());
    }
};

INT_PTR CALLBACK TableProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* state = reinterpret_cast<TableDialog*>(GetWindowLongPtrW(window, DWLP_USER));
    if (message == WM_INITDIALOG) {
        state = reinterpret_cast<TableDialog*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SetWindowTextW(window, Tr(L"OCR table"));
        SetDlgItemTextW(window, IDC_TABLE_HELP, Tr(L"Select a row and column to correct a cell before copying."));
        SetDlgItemTextW(window, IDC_TABLE_COLUMN_LABEL, Tr(L"Column"));
        SetDlgItemTextW(window, IDC_TABLE_CELL_LABEL, Tr(L"Cell text"));
        SetDlgItemTextW(window, IDC_TABLE_STRUCTURE, Tr(L"Rows and columns…"));
        SetDlgItemTextW(window, IDOK, Tr(L"Copy table"));
        SetDlgItemTextW(window, IDCANCEL, Tr(L"Close"));
        SendDlgItemMessageW(window, IDC_TABLE_CELL, EM_SETLIMITTEXT, 4096, 0);
        state->fill(window);
        return TRUE;
    }
    if (!state) return FALSE;
    if (message == WM_CLOSE) { EndDialog(window, IDCANCEL); return TRUE; }
    if (message == WM_NOTIFY && wparam == IDC_TABLE_GRID && !state->updating) {
        const auto* hdr = reinterpret_cast<NMHDR*>(lparam);
        if (hdr->code == NM_CLICK || hdr->code == NM_DBLCLK) {
            const auto* item = reinterpret_cast<NMITEMACTIVATE*>(lparam);
            state->select(window, item->iItem, item->iSubItem);
            if (hdr->code == NM_DBLCLK) SetFocus(GetDlgItem(window, IDC_TABLE_CELL));
        } else if (hdr->code == LVN_ITEMCHANGED) {
            const auto* item = reinterpret_cast<NMLISTVIEW*>(lparam);
            if ((item->uNewState & LVIS_SELECTED) && !(item->uOldState & LVIS_SELECTED))
                state->select(window, item->iItem, state->column);
        }
    }
    if (message == WM_COMMAND) {
        switch (LOWORD(wparam)) {
        case IDC_TABLE_COLUMN:
            if (!state->updating && HIWORD(wparam) == CBN_SELCHANGE)
                state->select(window, state->row, int(SendDlgItemMessageW(window, IDC_TABLE_COLUMN, CB_GETCURSEL, 0, 0)));
            return TRUE;
        case IDC_TABLE_CELL:
            if (!state->updating && HIWORD(wparam) == EN_CHANGE) state->change(window);
            return TRUE;
        case IDC_TABLE_STRUCTURE: state->structure(window); return TRUE;
        case IDOK:
            SetDlgItemTextW(window, IDC_TABLE_STATUS, Tr(CopyText(window, OcrTableText(state->table))
                ? L"Table copied. Paste it into your spreadsheet." : L"Could not copy the table."));
            return TRUE;
        case IDCANCEL: EndDialog(window, IDCANCEL); return TRUE;
        }
    }
    return state->theme.handle(window, message, wparam, lparam);
}

bool LooksLikeFormula(const std::wstring& value) {
    const auto first = value.find_first_not_of(L" ");
    if (first == value.npos || std::wstring_view(L"=+-@").find(value[first]) == std::wstring_view::npos) return false;
    if (value[first] != L'+' && value[first] != L'-') return true;
    const auto start = first + 1;
    const auto end = value.find_last_not_of(L' ') + 1;
    if (start == end || value[start] < L'0' || value[start] > L'9') return true;
    bool decimal = false;
    for (std::size_t at = start + 1; at < end; ++at) {
        if (value[at] >= L'0' && value[at] <= L'9') continue;
        if (decimal || (value[at] != L'.' && value[at] != L',')) return true;
        decimal = true;
    }
    return false;
}
}

OcrTable BuildOcrTable(const std::vector<OcrWord>& words) {
    if (words.empty() || words.size() > MaxWords) return {};
    std::vector<const OcrWord*> order;
    std::vector<int> heights;
    for (const auto& word : words) {
        if (word.text.empty() || IsRectEmpty(&word.bounds)) continue;
        order.push_back(&word);
        heights.push_back(Height(word.bounds));
    }
    if (order.empty()) return {};
    const auto median = heights.begin() + heights.size() / 2;
    std::nth_element(heights.begin(), median, heights.end());
    const int lineHeight = *median;
    const int rowTolerance = std::max(2, lineHeight * 5 / 8);
    const int wordGap = std::max(4, lineHeight * 9 / 10);
    std::sort(order.begin(), order.end(), [](const auto* a, const auto* b) { return MidY(*a) < MidY(*b); });
    std::vector<std::vector<const OcrWord*>> rows;
    for (const auto* word : order) {
        if (rows.empty() || MidY(*word) - MidY(*rows.back().front()) > rowTolerance) {
            if (rows.size() == MaxRows) return {};
            rows.emplace_back();
        }
        rows.back().push_back(word);
    }
    std::vector<std::vector<Cell>> cells;
    for (auto& row : rows) {
        std::sort(row.begin(), row.end(), [](const auto* a, const auto* b) { return a->bounds.left < b->bounds.left; });
        std::vector<Cell> line;
        for (const auto* word : row) {
            if (line.empty() || word->bounds.left - line.back().right > wordGap)
                line.push_back({word->bounds.left, word->bounds.right, word->text});
            else {
                line.back().right = std::max(line.back().right, int(word->bounds.right));
                line.back().text += L" " + word->text;
            }
        }
        if (line.size() > MaxColumns) return {};
        cells.push_back(std::move(line));
    }
    std::vector<std::size_t> rowOrder(cells.size());
    for (std::size_t i = 0; i < cells.size(); ++i) rowOrder[i] = i;
    std::stable_sort(rowOrder.begin(), rowOrder.end(),
        [&](std::size_t a, std::size_t b) { return cells[a].size() > cells[b].size(); });

    std::vector<Column> columns;
    for (const auto index : rowOrder) {
        auto& row = cells[index];
        std::vector<bool> used(columns.size(), false);
        for (auto& cell : row) {
            std::size_t nearest = columns.size();
            int distance = wordGap + 1;
            for (std::size_t j = 0; j < columns.size(); ++j) {
                if (used[j]) continue;
                const auto& candidate = columns[j];
                const bool overlap = std::min(candidate.right, cell.right) > std::max(candidate.left, cell.left);
                const int edge = std::min(std::abs(candidate.left - cell.left), std::abs(candidate.right - cell.right));
                const int score = overlap ? edge / 2 : edge + wordGap / 2;
                if (score < distance) { nearest = j; distance = score; }
            }
            if (nearest == columns.size()) {
                if (columns.size() == MaxColumns) return {};
                columns.push_back({cell.left, cell.right, nearest});
                used.push_back(false);
            }
            used[nearest] = true;
            cell.column = nearest;
        }
    }
    std::sort(columns.begin(), columns.end(), [](const auto& a, const auto& b) { return a.left < b.left; });
    std::vector<std::size_t> orderOfColumn(columns.size());
    for (std::size_t i = 0; i < columns.size(); ++i) orderOfColumn[columns[i].id] = i;
    OcrTable result(cells.size(), std::vector<std::wstring>(columns.size()));
    for (std::size_t i = 0; i < cells.size(); ++i)
        for (auto& cell : cells[i]) result[i][orderOfColumn[cell.column]] = std::move(cell.text);
    return result;
}

std::wstring OcrTableText(const OcrTable& table) {
    std::wstring text;
    for (std::size_t row = 0; row < table.size(); ++row) {
        if (row) text += L"\r\n";
        for (std::size_t column = 0; column < table[row].size(); ++column) {
            if (column) text += L'\t';
            auto value = table[row][column];
            for (auto& character : value)
                if (character < L' ') character = L' ';
            if (LooksLikeFormula(value)) text += L'\'';
            text += value;
        }
    }
    return text;
}

void ReviewOcrTable(HWND owner, const Appearance& appearance, const std::vector<OcrWord>& words) {
    auto table = BuildOcrTable(words);
    if (table.empty()) {
        MessageBoxW(owner, Tr(L"Could not build a table. Select a smaller area with clearly separated rows and columns."),
                    Tr(L"OCR table"), MB_OK | MB_ICONINFORMATION);
        return;
    }
    TableDialog state{appearance, table, {}};
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_OCR_TABLE), owner, TableProc,
                    reinterpret_cast<LPARAM>(&state));
}
