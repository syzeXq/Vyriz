#pragma once

#include "options.h"
#include <vector>
#include "appearance.h"
#include <memory>

enum class Mode { Inline, Quick, After, Scroll, Recording, WindowPick, Exact, ReadText, ReviewSensitive, Lens, DeferShare };
enum class EditorResult { Cancelled, Captured, Scroll, Failed, Copy, Save, SaveAs, Pin, Ocr, Record, ReviewSensitive, Lens, SharePreview, Share, LocalCapture, BindRegion, DeferShare, OcrCopy };
struct EditorInput {
    std::wstring file;
    bool picture = false;
    RECT screenRegion{};
    std::wstring outputLabel;
    std::wstring ocrLanguage{};
    RECT captureBounds{};
    bool previewShare = false, localOnly = false, pinResult = false, bindResult = false;
};
using EditorCallback = void (*)(EditorResult, Image, RECT);

void OpenEditor(HINSTANCE instance, Mode mode, bool rightButton, const Appearance& appearance, int importMegapixels,
                const AdvancedOptions& options, EditorCallback callback, const EditorInput& input = {}, Image document = {});
void FocusEditor();
void RefreshEditorDisplay();
std::vector<std::wstring> EditorDraftFiles();
void SetEditorDraftPath(const std::wstring& path);
void CloseEditor();
bool IsEditorOpen();
HWND GetEditorWindow();
const wchar_t* ToolbarLabel(int index);
int ConfigurableTools();
