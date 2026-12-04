#pragma once

#include "editor.h"

bool OpenLightCapture(HINSTANCE instance, const RECT& bounds, const AdvancedOptions& options,
                      EditorResult result, EditorCallback callback);
bool IsLightCaptureOpen();
void FocusLightCapture();
void CloseLightCapture();
