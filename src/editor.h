#pragma once

#include "image.h"
#include "appearance.h"
#include <memory>

enum class Mode { Inline, Quick, After, Scroll };
enum class EditorResult { Cancelled, Captured, Scroll, Failed };
using EditorCallback = void (*)(EditorResult, Image, RECT);

void OpenEditor(HINSTANCE instance, Mode mode, bool rightButton, const Appearance& appearance, int importMegapixels,
                EditorCallback callback);
void CloseEditor();
bool IsEditorOpen();
