#pragma once
#include <windows.h>

// Registers the "Scintilla" window class used by the original RC7 editor area.
// This is a self-contained GDI reimplementation of the small subset of the
// Scintilla control that RC7 2017 uses (Lua highlighting, plain text editing).
void RegisterScintillaClass(HINSTANCE hInst);

// Equivalent of FUN_00448570 in the original: applies RC7's editor settings.
void EditorApplySettings(HWND editor, bool wordWrap);
