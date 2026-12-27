// Minimal, self-contained replacement for the SciLexer.dll "Scintilla" child
// window used by RC7 2017.  Renders inside a DPI-unaware Win32 process with
// GDI, so it is virtualized by Windows exactly like the original control.
//
// Layout constants were measured on the original control (SCI_* queries):
//   line 1 "Scintilla" style 0x40311044, WS_EX_CLIENTEDGE; native scrollbars
//   margin 1 width 16 px, style 33 background 0xF0F0F0 (band left of text)
//   default style 32: Trebuchet MS 10 pt, white background
//   SCI_TEXTHEIGHT = 18 px, default tab width 8, scroll width tracking on
//   scrollbars appear only when needed (WS_VSCROLL toggled, horizontal hidden
//   through ShowScrollBar until content is wider than the view)
#define NOMINMAX
#include "editor.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>
#include <vector>

namespace {

const int kMarginWidth = 16;   // logical px, light-gray margin band (margin 1)
const int kTextPad = 1;        // Scintilla starts the text 1 px right of the margin
const int kTabSize = 8;        // Scintilla default tab width
const int kCaretTimer = 1;

// Lua style numbers used by RC7's original SciLexer setup (FUN_00448570).
const unsigned char ST_DEFAULT = 0;
const unsigned char ST_COMMENT = 1;
const unsigned char ST_COMMENTLINE = 2;
const unsigned char ST_COMMENTDOC = 3;
const unsigned char ST_NUMBER = 4;
const unsigned char ST_STRING = 6;
const unsigned char ST_CHARACTER = 7;
const unsigned char ST_LITERALSTRING = 8;
const unsigned char ST_OPERATOR = 10;
const unsigned char ST_IDENTIFIER = 11;
const unsigned char ST_STRINGEOL = 12;
const unsigned char ST_WORD3 = 14; // keywords (bold, dark blue)
const unsigned char ST_LABEL = 20; // Lua 5.2 labels ::name::

struct VisLine {
    size_t start;
    size_t end;
};

struct Editor {
    HWND hwnd = nullptr;
    std::string text;          // internal '\n' line endings
    std::vector<unsigned char> styles;
    bool stylesDirty = true;

    std::vector<size_t> lineStarts;
    std::vector<VisLine> vis;

    size_t caret = 0;
    size_t anchor = 0;
    int scrollX = 0;           // logical px
    int scrollY = 0;           // logical px, always a multiple of lineH
    bool wrap = false;
    bool focused = false;
    bool caretOn = true;
    bool mouseDown = false;
    int desiredX = -1;

    bool needV = false;
    bool needH = false;
    bool updating = false;

    HFONT font = nullptr;
    HFONT fontBold = nullptr;
    int lineH = 18;
    int fontAscent = 12;

    ~Editor() {
        if (font) DeleteObject(font);
        if (fontBold) DeleteObject(fontBold);
    }
};

bool IsKeyword(const std::string& s) {
    // Exact keyword string loaded by the original: SCI_SETKEYWORDS(2, ...)
    static const char* const kKeywords[] = {
        "and", "break", "do", "else", "elseif", "end", "false", "for",
        "function", "if", "while", "in", "local", "nil", "not", "or",
        "repeat", "return", "then", "true", "until", "print", "pcall",
        "coroutine", "string", "math"
    };
    for (const char* k : kKeywords) {
        if (s == k) return true;
    }
    return false;
}

bool IsWordChar(unsigned char c) {
    return c < 0x80 && (std::isalnum(c) != 0 || c == '_');
}

bool IsWordStart(unsigned char c) {
    return c < 0x80 && (std::isalpha(c) != 0 || c == '_');
}

// If text[pos] starts a Lua long bracket [=*[ returns the number of '=',
// otherwise -1.
int LongBracketLevel(const std::string& t, size_t pos) {
    if (pos >= t.size() || t[pos] != '[') return -1;
    size_t j = pos + 1;
    int eq = 0;
    while (j < t.size() && t[j] == '=') {
        ++eq;
        ++j;
    }
    if (j < t.size() && t[j] == '[') return eq;
    return -1;
}

// Returns the index just past the closing ]=*] if it starts at pos, else 0.
size_t LongBracketClose(const std::string& t, size_t pos, int eq) {
    if (pos >= t.size() || t[pos] != ']') return 0;
    size_t j = pos + 1;
    int got = 0;
    while (j < t.size() && t[j] == '=' && got <= eq) {
        ++got;
        ++j;
    }
    if (got == eq && j < t.size() && t[j] == ']') return j + 1;
    return 0;
}

// Mirrors the Scintilla Lua lexer used by RC7 (verified against the original
// with SCI_GETSTYLEAT): keywords -> 14, identifiers (which may contain '.'
// followed by a word character) -> 11, numbers -> 4, block comments -> 1,
// line comments -> 2, "..." -> 6, '...' -> 7, [[...]] -> 8, unterminated
// quoted strings -> 12, labels ::name:: -> 20, operators -> 10.
void Tokenize(Editor* e) {
    const std::string& t = e->text;
    const size_t n = t.size();
    e->styles.assign(n, ST_DEFAULT);
    e->stylesDirty = false;

    int mode = 0;   // 0 normal, 1 block comment, 2 long string
    int modeEq = 0; // number of '=' in the active long bracket
    size_t i = 0;

    while (i < n) {
        if (mode == 1) {
            size_t close = LongBracketClose(t, i, modeEq);
            if (close) {
                for (size_t k = i; k < close; ++k) e->styles[k] = ST_COMMENT;
                i = close;
                mode = 0;
            } else {
                e->styles[i] = ST_COMMENT;
                ++i;
            }
            continue;
        }
        if (mode == 2) {
            size_t close = LongBracketClose(t, i, modeEq);
            if (close) {
                for (size_t k = i; k < close; ++k) e->styles[k] = ST_LITERALSTRING;
                i = close;
                mode = 0;
            } else {
                e->styles[i] = ST_LITERALSTRING;
                ++i;
            }
            continue;
        }

        const unsigned char c = static_cast<unsigned char>(t[i]);

        // Comments: --[[ long ]] or -- line
        if (c == '-' && i + 1 < n && t[i + 1] == '-') {
            int lvl = LongBracketLevel(t, i + 2);
            if (lvl >= 0) {
                size_t openLen = static_cast<size_t>(lvl) + 4; // --[=*[
                size_t endOpen = std::min(n, i + openLen);
                for (size_t k = i; k < endOpen; ++k) e->styles[k] = ST_COMMENT;
                i = endOpen;
                mode = 1;
                modeEq = lvl;
            } else {
                size_t j = t.find('\n', i);
                if (j == std::string::npos) j = n;
                for (size_t k = i; k < j; ++k) e->styles[k] = ST_COMMENTLINE;
                i = j;
            }
            continue;
        }

        // Long strings [[ ... ]] / [=[ ... ]=]
        if (c == '[') {
            int lvl = LongBracketLevel(t, i);
            if (lvl >= 0) {
                size_t openLen = static_cast<size_t>(lvl) + 2;
                size_t endOpen = std::min(n, i + openLen);
                for (size_t k = i; k < endOpen; ++k) e->styles[k] = ST_LITERALSTRING;
                i = endOpen;
                mode = 2;
                modeEq = lvl;
                continue;
            }
        }

        // Quoted strings; an unterminated one is STRINGEOL up to the line end.
        if (c == '"' || c == '\'') {
            const char q = static_cast<char>(c);
            size_t j = i + 1;
            bool closed = false;
            while (j < n && t[j] != '\n') {
                if (t[j] == '\\' && j + 1 < n && t[j + 1] != '\n') {
                    j += 2;
                    continue;
                }
                if (t[j] == q) {
                    ++j;
                    closed = true;
                    break;
                }
                ++j;
            }
            unsigned char st;
            if (!closed) st = ST_STRINGEOL;
            else st = (q == '"') ? ST_STRING : ST_CHARACTER;
            for (size_t k = i; k < j; ++k) e->styles[k] = st;
            i = j;
            continue;
        }

        // Numbers (decimal, hex, hex floats; suffix letters are accepted).
        if (std::isdigit(c) || (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(t[i + 1])))) {
            size_t j = i;
            if (c == '0' && i + 1 < n && (t[i + 1] == 'x' || t[i + 1] == 'X')) {
                j = i + 2;
                while (j < n && (std::isxdigit(static_cast<unsigned char>(t[j])) || t[j] == '.')) ++j;
                if (j < n && (t[j] == 'p' || t[j] == 'P')) {
                    size_t k = j + 1;
                    if (k < n && (t[k] == '+' || t[k] == '-')) ++k;
                    size_t digits = k;
                    while (k < n && std::isdigit(static_cast<unsigned char>(t[k]))) ++k;
                    if (k > digits) j = k;
                }
            } else {
                while (j < n && (std::isdigit(static_cast<unsigned char>(t[j])) || t[j] == '.')) ++j;
                bool exponent = false;
                if (j < n && (t[j] == 'e' || t[j] == 'E')) {
                    exponent = true;
                    ++j;
                    if (j < n && (t[j] == '+' || t[j] == '-')) ++j;
                    while (j < n && std::isdigit(static_cast<unsigned char>(t[j]))) ++j;
                }
                if (!exponent) {
                    while (j < n && (std::isalnum(static_cast<unsigned char>(t[j])) || t[j] == '_')) ++j;
                }
            }
            for (size_t k = i; k < j; ++k) e->styles[k] = ST_NUMBER;
            i = j;
            continue;
        }

        // Labels ::name::
        if (c == ':' && i + 1 < n && t[i + 1] == ':') {
            size_t j = i + 2;
            while (j < n && IsWordChar(static_cast<unsigned char>(t[j]))) ++j;
            if (j + 1 < n && t[j] == ':' && t[j + 1] == ':') j += 2;
            for (size_t k = i; k < j; ++k) e->styles[k] = ST_LABEL;
            i = j;
            continue;
        }

        // Identifiers / keywords (may absorb ".name" segments).
        if (IsWordStart(c)) {
            size_t j = i + 1;
            while (j < n) {
                if (IsWordChar(static_cast<unsigned char>(t[j]))) {
                    ++j;
                } else if (t[j] == '.' && j + 1 < n &&
                           IsWordChar(static_cast<unsigned char>(t[j + 1]))) {
                    j += 2;
                } else {
                    break;
                }
            }
            unsigned char st = IsKeyword(t.substr(i, j - i)) ? ST_WORD3 : ST_IDENTIFIER;
            for (size_t k = i; k < j; ++k) e->styles[k] = st;
            i = j;
            continue;
        }

        // Operators
        if (std::strchr("+-*/%^#=~<>(){}[];:,.", static_cast<int>(c)) != nullptr && c != 0) {
            e->styles[i] = ST_OPERATOR;
            ++i;
            continue;
        }

        e->styles[i] = ST_DEFAULT;
        ++i;
    }
}

void BuildLineStarts(Editor* e) {
    e->lineStarts.clear();
    e->lineStarts.push_back(0);
    for (size_t i = 0; i < e->text.size(); ++i) {
        if (e->text[i] == '\n') e->lineStarts.push_back(i + 1);
    }
}

int MeasureString(HDC hdc, const char* s, int len) {
    if (len <= 0) return 0;
    SIZE sz{ 0, 0 };
    GetTextExtentPoint32A(hdc, s, len, &sz);
    return sz.cx;
}

unsigned char StyleAt(Editor* e, size_t pos) {
    return (pos < e->styles.size()) ? e->styles[pos] : ST_DEFAULT;
}

// Width of the styled text [a,b) when starting at character column *col
// (tabs are expanded to the next multiple of kTabSize).  *col is advanced.
int StyledWidth(HDC hdc, Editor* e, size_t a, size_t b, int& col) {
    int x = 0;
    size_t pos = a;
    std::string buf;
    while (pos < b) {
        unsigned char st = StyleAt(e, pos);
        size_t runEnd = pos + 1;
        while (runEnd < b && StyleAt(e, runEnd) == st) ++runEnd;
        buf.clear();
        for (size_t i = pos; i < runEnd; ++i) {
            char ch = e->text[i];
            if (ch == '\t') {
                int spaces = kTabSize - (col % kTabSize);
                buf.append(static_cast<size_t>(spaces), ' ');
                col += spaces;
            } else {
                buf.push_back(ch);
                ++col;
            }
        }
        if (!buf.empty()) {
            HGDIOBJ old = SelectObject(hdc, (st == ST_WORD3) ? e->fontBold : e->font);
            SIZE sz{ 0, 0 };
            GetTextExtentPoint32A(hdc, buf.c_str(), static_cast<int>(buf.size()), &sz);
            x += sz.cx;
            SelectObject(hdc, old);
        }
        pos = runEnd;
    }
    return x;
}

int MeasureLineWidth(HDC hdc, Editor* e, size_t start, size_t end) {
    int col = 0;
    return StyledWidth(hdc, e, start, end, col);
}

int MaxLineWidth(Editor* e) {
    if (e->stylesDirty || e->styles.size() != e->text.size()) Tokenize(e);
    BuildLineStarts(e);
    HDC hdc = GetDC(e->hwnd);
    int best = 0;
    for (size_t li = 0; li < e->lineStarts.size(); ++li) {
        size_t start = e->lineStarts[li];
        size_t end = (li + 1 < e->lineStarts.size()) ? e->lineStarts[li + 1] - 1 : e->text.size();
        int w = MeasureLineWidth(hdc, e, start, end);
        if (w > best) best = w;
    }
    ReleaseDC(e->hwnd, hdc);
    return best;
}

void BuildLayout(Editor* e, int textW) {
    BuildLineStarts(e);
    e->vis.clear();

    if (!e->wrap) {
        for (size_t li = 0; li < e->lineStarts.size(); ++li) {
            size_t start = e->lineStarts[li];
            size_t end = (li + 1 < e->lineStarts.size()) ? e->lineStarts[li + 1] - 1 : e->text.size();
            e->vis.push_back({ start, end });
        }
        return;
    }

    if (textW < 20) textW = 20;
    HDC hdc = GetDC(e->hwnd);

    for (size_t li = 0; li < e->lineStarts.size(); ++li) {
        size_t start = e->lineStarts[li];
        size_t end = (li + 1 < e->lineStarts.size()) ? e->lineStarts[li + 1] - 1 : e->text.size();
        if (start >= end) {
            e->vis.push_back({ start, end });
            continue;
        }
        size_t pos = start;
        int col = 0;
        while (pos < end) {
            int width = 0;
            size_t lastBreak = std::string::npos;
            size_t j = pos;
            while (j < end) {
                char ch = e->text[j];
                int w = 0;
                HGDIOBJ old = SelectObject(hdc, (StyleAt(e, j) == ST_WORD3) ? e->fontBold : e->font);
                if (ch == '\t') {
                    int spaces = kTabSize - (col % kTabSize);
                    w = MeasureString(hdc, "            ", std::min(spaces, 12));
                } else {
                    w = MeasureString(hdc, &ch, 1);
                }
                SelectObject(hdc, old);
                if (width + w > textW && j > pos) {
                    break;
                }
                width += w;
                if (ch == '\t') col += kTabSize - (col % kTabSize);
                else ++col;
                ++j;
                if (ch == ' ' || ch == '\t' || ch == '-' || ch == ',' || ch == ';') lastBreak = j;
            }
            if (j < end && lastBreak != std::string::npos && lastBreak > pos) {
                j = lastBreak;
            }
            if (j == pos) j = pos + 1;
            e->vis.push_back({ pos, j });
            pos = j;
        }
    }
    ReleaseDC(e->hwnd, hdc);
}

int ClientHeight(Editor* e) {
    RECT rc;
    GetClientRect(e->hwnd, &rc);
    return rc.bottom - rc.top;
}

int ClientWidth(Editor* e) {
    RECT rc;
    GetClientRect(e->hwnd, &rc);
    return rc.right - rc.left;
}

void ClampScroll(Editor* e) {
    RECT rc;
    GetClientRect(e->hwnd, &rc);
    const int ch = rc.bottom;
    const int pageLines = std::max(1, ch / e->lineH);
    int maxFirst = std::max(0, static_cast<int>(e->vis.size()) - pageLines);
    int first = e->scrollY / e->lineH;
    if (first < 0) first = 0;
    if (first > maxFirst) first = maxFirst;
    e->scrollY = first * e->lineH;

    int maxX = 0;
    if (e->needH && !e->wrap) {
        HDC hdc = GetDC(e->hwnd);
        int maxW = 0;
        for (const VisLine& vl : e->vis) {
            int w = MeasureLineWidth(hdc, e, vl.start, vl.end);
            if (w > maxW) maxW = w;
        }
        ReleaseDC(e->hwnd, hdc);
        maxX = std::max(0, maxW - (static_cast<int>(rc.right) - kMarginWidth));
    }
    if (e->scrollX < 0) e->scrollX = 0;
    if (e->scrollX > maxX) e->scrollX = maxX;
}

int FindVisual(Editor* e, size_t off) {
    if (e->vis.empty()) return 0;
    for (size_t i = 0; i < e->vis.size(); ++i) {
        if (off >= e->vis[i].start && off <= e->vis[i].end) {
            return static_cast<int>(i);
        }
    }
    return static_cast<int>(e->vis.size()) - 1;
}

int ColumnX(Editor* e, size_t offInLine) {
    size_t start = 0;
    if (offInLine > 0) {
        size_t p = e->text.rfind('\n', offInLine - 1);
        start = (p == std::string::npos) ? 0 : p + 1;
    }
    HDC hdc = GetDC(e->hwnd);
    int col = 0;
    int w = StyledWidth(hdc, e, start, offInLine, col);
    ReleaseDC(e->hwnd, hdc);
    return w;
}

void UpdateScrollInfo(Editor* e) {
    RECT rc;
    GetClientRect(e->hwnd, &rc);
    const int cw = rc.right;
    const int ch = rc.bottom;
    const int pageLines = std::max(1, ch / e->lineH);
    if (e->needV) {
        SCROLLINFO si;
        ZeroMemory(&si, sizeof(si));
        si.cbSize = sizeof(si);
        si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        si.nMin = 0;
        si.nMax = std::max(0, static_cast<int>(e->vis.size()) - 1);
        si.nPage = static_cast<UINT>(pageLines);
        si.nPos = e->scrollY / e->lineH;
        SetScrollInfo(e->hwnd, SB_VERT, &si, TRUE);
    }
    if (e->needH) {
        HDC hdc = GetDC(e->hwnd);
        int maxW = 0;
        for (const VisLine& vl : e->vis) {
            int w = MeasureLineWidth(hdc, e, vl.start, vl.end);
            if (w > maxW) maxW = w;
        }
        ReleaseDC(e->hwnd, hdc);
        SCROLLINFO si;
        ZeroMemory(&si, sizeof(si));
        si.cbSize = sizeof(si);
        si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        si.nMin = 0;
        si.nMax = std::max(1, maxW);
        si.nPage = static_cast<UINT>(std::max(1, cw - kMarginWidth));
        si.nPos = e->scrollX;
        SetScrollInfo(e->hwnd, SB_HORZ, &si, TRUE);
    }
}

// Recomputes the visual layout and shows/hides the native scrollbars exactly
// when Scintilla would: vertical when the text is taller than the view,
// horizontal (wrap off only) when the longest line is wider than the view.
void Relayout(Editor* e) {
    if (e->updating) return;
    if (!IsWindow(e->hwnd)) return;
    e->updating = true;

    RECT rc;
    GetClientRect(e->hwnd, &rc);
    const int curW = rc.right;
    const int curH = rc.bottom;
    const int vsw = GetSystemMetrics(SM_CXVSCROLL);
    const int hsw = GetSystemMetrics(SM_CYHSCROLL);
    // Full client area without any scrollbars.
    const int fullW = curW + (e->needV ? vsw : 0);
    const int fullH = curH + (e->needH ? hsw : 0);

    if (e->stylesDirty || e->styles.size() != e->text.size()) Tokenize(e);

    bool needV = false;
    bool needH = false;
    int maxW = 0;

    if (e->wrap) {
        BuildLayout(e, std::max(20, fullW - kMarginWidth));
        needV = static_cast<int>(e->vis.size()) * e->lineH > fullH;
        if (needV) {
            // Rewrap at the narrower width left by the vertical scrollbar.
            BuildLayout(e, std::max(20, fullW - vsw - kMarginWidth));
        }
    } else {
        BuildLayout(e, std::max(20, fullW - kMarginWidth));
        maxW = MaxLineWidth(e);
        needH = maxW > fullW - kMarginWidth;
        needV = static_cast<int>(e->vis.size()) * e->lineH > fullH - (needH ? hsw : 0);
        if (needV && !needH) {
            needH = maxW > fullW - vsw - kMarginWidth;
        }
    }

    if (needV != e->needV) {
        ShowScrollBar(e->hwnd, SB_VERT, needV ? TRUE : FALSE);
        e->needV = needV;
    }
    if (needH != e->needH) {
        ShowScrollBar(e->hwnd, SB_HORZ, needH ? TRUE : FALSE);
        e->needH = needH;
    }

    GetClientRect(e->hwnd, &rc);
    if (e->wrap) {
        BuildLayout(e, std::max(20, static_cast<int>(rc.right) - kMarginWidth));
    }

    // Scintilla aligns vertical scrolling to whole lines; clamp using line units.
    const int pageLines = std::max(1, static_cast<int>(rc.bottom) / e->lineH);
    const int maxFirst = std::max(0, static_cast<int>(e->vis.size()) - pageLines);
    int first = e->scrollY / e->lineH;
    if (first < 0) first = 0;
    if (first > maxFirst) first = maxFirst;
    e->scrollY = first * e->lineH;

    int maxX = 0;
    if (needH && !e->wrap) {
        maxX = std::max(0, maxW - (static_cast<int>(rc.right) - kMarginWidth));
    }
    if (e->scrollX < 0) e->scrollX = 0;
    if (e->scrollX > maxX) e->scrollX = maxX;

    UpdateScrollInfo(e);
    e->updating = false;
    InvalidateRect(e->hwnd, nullptr, FALSE);
}

void EnsureCaretVisible(Editor* e) {
    if (e->vis.empty()) return;
    RECT rc;
    GetClientRect(e->hwnd, &rc);
    const int ch = rc.bottom;
    const int cw = rc.right;
    const int pageLines = std::max(1, ch / e->lineH);

    int vi = FindVisual(e, e->caret);
    int first = e->scrollY / e->lineH;
    if (vi < first) first = vi;
    else if (vi >= first + pageLines) first = vi - pageLines + 1;
    const int maxFirst = std::max(0, static_cast<int>(e->vis.size()) - pageLines);
    if (first > maxFirst) first = maxFirst;
    if (first < 0) first = 0;
    e->scrollY = first * e->lineH;

    if (e->needH && !e->wrap) {
        HDC hdc = GetDC(e->hwnd);
        const VisLine& vl = e->vis[vi];
        int col = 0;
        int cx = StyledWidth(hdc, e, vl.start, std::min(e->caret, vl.end), col);
        int lineW = 0;
        for (const VisLine& l : e->vis) {
            int c2 = 0;
            int w2 = StyledWidth(hdc, e, l.start, l.end, c2);
            if (w2 > lineW) lineW = w2;
        }
        ReleaseDC(e->hwnd, hdc);
        const int viewW = cw - kMarginWidth;
        if (cx < e->scrollX) {
            e->scrollX = cx;
        } else if (cx > e->scrollX + viewW - 2) {
            e->scrollX = cx - viewW + 2;
        }
        // The scroll width tracks the longest line, not just the caret line.
        int maxX = std::max(0, lineW - viewW);
        if (e->scrollX > maxX) e->scrollX = maxX;
        if (e->scrollX < 0) e->scrollX = 0;
    }
}

void ResetBlink(Editor* e) {
    e->caretOn = true;
    if (e->focused) {
        KillTimer(e->hwnd, kCaretTimer);
        UINT t = GetCaretBlinkTime();
        if (t == 0 || t == static_cast<UINT>(-1)) t = 530;
        SetTimer(e->hwnd, kCaretTimer, t, nullptr);
    }
}

void OnTextChanged(Editor* e) {
    if (e->caret > e->text.size()) e->caret = e->text.size();
    if (e->anchor > e->text.size()) e->anchor = e->text.size();
    e->stylesDirty = true;
    e->desiredX = -1;
}

void DeleteSelection(Editor* e) {
    if (e->caret == e->anchor) return;
    size_t a = std::min(e->caret, e->anchor);
    size_t b = std::max(e->caret, e->anchor);
    e->text.erase(a, b - a);
    e->caret = e->anchor = a;
    OnTextChanged(e);
}

void ReplaceSelection(Editor* e, const std::string& s) {
    DeleteSelection(e);
    if (e->caret > e->text.size()) e->caret = e->text.size();
    e->text.insert(e->caret, s);
    e->caret += s.size();
    e->anchor = e->caret;
    OnTextChanged(e);
}

std::string NormalizeNewlines(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\r') {
            if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
            out.push_back('\n');
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::string ToCRLF(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 32);
    for (char c : s) {
        if (c == '\n') out.push_back('\r');
        out.push_back(c);
    }
    return out;
}

void SetEditorText(Editor* e, const char* s) {
    e->text = NormalizeNewlines(s ? s : "");
    e->caret = e->anchor = 0;
    e->scrollY = 0;
    e->scrollX = 0;
    e->desiredX = -1;
    OnTextChanged(e);
    Relayout(e);
}

void CopySelection(Editor* e, bool cut) {
    if (e->caret == e->anchor) return;
    size_t a = std::min(e->caret, e->anchor);
    size_t b = std::max(e->caret, e->anchor);
    std::string s = ToCRLF(e->text.substr(a, b - a));
    if (OpenClipboard(e->hwnd)) {
        EmptyClipboard();
        HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, s.size() + 1);
        if (h) {
            char* dst = static_cast<char*>(GlobalLock(h));
            if (dst) {
                std::memcpy(dst, s.c_str(), s.size() + 1);
                GlobalUnlock(h);
                SetClipboardData(CF_TEXT, h);
            } else {
                GlobalFree(h);
            }
        }
        CloseClipboard();
    }
    if (cut) {
        DeleteSelection(e);
        Relayout(e);
    }
}

void PasteClipboard(Editor* e) {
    if (!OpenClipboard(e->hwnd)) return;
    HANDLE h = GetClipboardData(CF_TEXT);
    std::string s;
    if (h) {
        const char* p = static_cast<const char*>(GlobalLock(h));
        if (p) {
            s = NormalizeNewlines(p);
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    if (!s.empty()) {
        ReplaceSelection(e, s);
        Relayout(e);
        EnsureCaretVisible(e);
        Relayout(e);
    }
}

int HitTest(Editor* e, int x, int y) {
    if (e->vis.empty()) return 0;
    int vi = (y + e->scrollY) / e->lineH;
    if (vi < 0) vi = 0;
    if (vi >= static_cast<int>(e->vis.size())) vi = static_cast<int>(e->vis.size()) - 1;
    const VisLine& vl = e->vis[vi];
    if (x <= kMarginWidth) return static_cast<int>(vl.start);

    int relX = x - (kMarginWidth + kTextPad) + e->scrollX;
    HDC hdc = GetDC(e->hwnd);
    size_t pos = vl.start;
    int cur = 0;
    int col = 0;
    while (pos < vl.end) {
        char ch = e->text[pos];
        int w = 0;
        HGDIOBJ old = SelectObject(hdc, (StyleAt(e, pos) == ST_WORD3) ? e->fontBold : e->font);
        if (ch == '\t') {
            int spaces = kTabSize - (col % kTabSize);
            w = MeasureString(hdc, "            ", std::min(spaces, 12));
        } else {
            w = MeasureString(hdc, &ch, 1);
        }
        SelectObject(hdc, old);
        if (cur + w / 2 > relX) break;
        cur += w;
        if (ch == '\t') col += kTabSize - (col % kTabSize);
        else ++col;
        ++pos;
    }
    ReleaseDC(e->hwnd, hdc);
    return static_cast<int>(pos);
}

void MoveCaretTo(Editor* e, size_t off, bool extend) {
    if (off > e->text.size()) off = e->text.size();
    e->caret = off;
    if (!extend) e->anchor = off;
    e->desiredX = -1;
    EnsureCaretVisible(e);
    ResetBlink(e);
    Relayout(e);
}

size_t LineStartOf(Editor* e, size_t off) {
    if (off == 0) return 0;
    size_t p = e->text.rfind('\n', off - 1);
    return (p == std::string::npos) ? 0 : p + 1;
}

size_t LineEndOf(Editor* e, size_t off) {
    size_t p = e->text.find('\n', off);
    return (p == std::string::npos) ? e->text.size() : p;
}

size_t PrevWord(Editor* e, size_t off) {
    while (off > 0 && std::isspace(static_cast<unsigned char>(e->text[off - 1]))) --off;
    while (off > 0 && (std::isalnum(static_cast<unsigned char>(e->text[off - 1])) || e->text[off - 1] == '_')) --off;
    return off;
}

size_t NextWord(Editor* e, size_t off) {
    size_t n = e->text.size();
    while (off < n && (std::isalnum(static_cast<unsigned char>(e->text[off])) || e->text[off] == '_')) ++off;
    while (off < n && std::isspace(static_cast<unsigned char>(e->text[off]))) ++off;
    return off;
}

size_t OffsetAtColumnX(Editor* e, size_t lineStart, size_t lineEnd, int wantX) {
    HDC hdc = GetDC(e->hwnd);
    size_t pos = lineStart;
    int cur = 0;
    int col = 0;
    while (pos < lineEnd) {
        char ch = e->text[pos];
        int w = 0;
        HGDIOBJ old = SelectObject(hdc, (StyleAt(e, pos) == ST_WORD3) ? e->fontBold : e->font);
        if (ch == '\t') {
            int spaces = kTabSize - (col % kTabSize);
            w = MeasureString(hdc, "            ", std::min(spaces, 12));
        } else {
            w = MeasureString(hdc, &ch, 1);
        }
        SelectObject(hdc, old);
        if (cur + w / 2 > wantX) break;
        cur += w;
        if (ch == '\t') col += kTabSize - (col % kTabSize);
        else ++col;
        ++pos;
    }
    ReleaseDC(e->hwnd, hdc);
    return pos;
}

void MoveVertical(Editor* e, int dir, bool extend) {
    int vi = FindVisual(e, e->caret);
    int target = vi + dir;
    if (target < 0) {
        MoveCaretTo(e, 0, extend);
        return;
    }
    if (target >= static_cast<int>(e->vis.size())) {
        MoveCaretTo(e, e->text.size(), extend);
        return;
    }
    if (e->desiredX < 0) e->desiredX = ColumnX(e, e->caret);
    size_t off = OffsetAtColumnX(e, e->vis[target].start, e->vis[target].end, e->desiredX);
    if (off > e->text.size()) off = e->text.size();
    e->caret = off;
    if (!extend) e->anchor = off;
    EnsureCaretVisible(e);
    ResetBlink(e);
    Relayout(e);
}

COLORREF StyleColor(unsigned char st) {
    switch (st) {
    case ST_COMMENT:
    case ST_COMMENTLINE:
    case ST_COMMENTDOC:      return RGB(0, 138, 0);     // COLORREF 0x008a00
    case ST_NUMBER:          return RGB(58, 171, 214);  // COLORREF 0xd6ab3a
    case ST_STRING:
    case ST_CHARACTER:
    case ST_LITERALSTRING:   return RGB(127, 58, 193);  // COLORREF 0xc13a7f
    case ST_OPERATOR:        return RGB(127, 127, 0);   // COLORREF 0x007f7f
    case ST_WORD3:           return RGB(0, 0, 125);     // COLORREF 0x7d0000
    default:                 return RGB(0, 0, 0);       // default / ident / stringeol / label
    }
}

void PaintEditor(Editor* e, HDC target) {
    RECT rc;
    GetClientRect(e->hwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    if (e->stylesDirty || e->styles.size() != e->text.size()) Tokenize(e);
    BuildLayout(e, std::max(20, w - kMarginWidth));

    HDC mem = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    // White editing surface and the light gray margin band (style 33 back).
    RECT all{ 0, 0, w, h };
    HBRUSH white = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(mem, &all, white);
    DeleteObject(white);

    HBRUSH band = CreateSolidBrush(RGB(240, 240, 240));
    RECT leftBand{ 0, 0, kMarginWidth, h };
    FillRect(mem, &leftBand, band);
    DeleteObject(band);

    int saved = SaveDC(mem);
    IntersectClipRect(mem, kMarginWidth, 0, w, h);
    SetBkMode(mem, TRANSPARENT);

    const int textOffX = kMarginWidth + kTextPad - e->scrollX;
    const int first = std::max(0, e->scrollY / e->lineH);
    const int last = std::min(static_cast<int>(e->vis.size()), (e->scrollY + h) / e->lineH + 2);

    // Selection highlight
    if (e->caret != e->anchor) {
        size_t sa = std::min(e->caret, e->anchor);
        size_t sb = std::max(e->caret, e->anchor);
        HBRUSH selBrush = CreateSolidBrush(RGB(192, 192, 192));
        for (int vi = first; vi < last; ++vi) {
            const VisLine& vl = e->vis[vi];
            if (vl.end <= sa || vl.start >= sb) continue;
            size_t a = std::max(vl.start, sa);
            size_t b = std::min(vl.end, sb);
            int x1 = textOffX + ColumnX(e, a) - ColumnX(e, vl.start);
            int x2 = textOffX + ColumnX(e, b) - ColumnX(e, vl.start);
            int y = vi * e->lineH - e->scrollY;
            RECT r{ x1, y, x2, y + e->lineH };
            if (r.right > r.left) FillRect(mem, &r, selBrush);
        }
        DeleteObject(selBrush);
    }

    // Text runs
    for (int vi = first; vi < last; ++vi) {
        const VisLine& vl = e->vis[vi];
        int y = vi * e->lineH - e->scrollY;
        int x = textOffX;
        int col = 0;
        size_t pos = vl.start;
        std::string disp;
        while (pos < vl.end) {
            unsigned char st = StyleAt(e, pos);
            size_t runEnd = pos + 1;
            while (runEnd < vl.end && StyleAt(e, runEnd) == st) ++runEnd;
            disp.clear();
            for (size_t i = pos; i < runEnd; ++i) {
                char ch = e->text[i];
                if (ch == '\t') {
                    int spaces = kTabSize - (col % kTabSize);
                    disp.append(static_cast<size_t>(spaces), ' ');
                    col += spaces;
                } else {
                    disp.push_back(ch);
                    ++col;
                }
            }
            if (!disp.empty()) {
                HFONT f = (st == ST_WORD3) ? e->fontBold : e->font;
                HGDIOBJ oldFont = SelectObject(mem, f);
                SetTextColor(mem, StyleColor(st));
                TextOutA(mem, x, y, disp.c_str(), static_cast<int>(disp.size()));
                SIZE sz{ 0, 0 };
                GetTextExtentPoint32A(mem, disp.c_str(), static_cast<int>(disp.size()), &sz);
                x += sz.cx;
                SelectObject(mem, oldFont);
            }
            pos = runEnd;
        }
    }

    // Caret (Scintilla draws a black bar over the full line height)
    if (e->focused && e->caretOn) {
        int vi = FindVisual(e, e->caret);
        if (vi >= first && vi < last + 1) {
            const VisLine& vl = e->vis[vi];
            size_t c = std::min(e->caret, vl.end);
            int cx = textOffX + ColumnX(e, c) - ColumnX(e, vl.start);
            int cy = vi * e->lineH - e->scrollY;
            if (cx >= kMarginWidth - 1 && cx < w) {
                RECT cr{ cx, cy, cx + 1, cy + e->lineH };
                HBRUSH cb = CreateSolidBrush(RGB(0, 0, 0));
                FillRect(mem, &cr, cb);
                DeleteObject(cb);
            }
        }
    }

    RestoreDC(mem, saved);

    BitBlt(target, 0, 0, w, h, mem, 0, 0, SRCCOPY);

    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void InitEditor(Editor* e) {
    HDC screen = GetDC(nullptr);
    int dpiY = GetDeviceCaps(screen, LOGPIXELSY);
    if (dpiY <= 0) dpiY = 96;
    int height = -MulDiv(10, dpiY, 72); // SCI_STYLESETSIZE(32, 10) on Trebuchet MS

    // Scintilla's SC_EFF_QUALITY_DEFAULT maps to DEFAULT_QUALITY; this also
    // reproduces the original advance widths (SCI_GETSCROLLWIDTH = 210 for the
    // sample line; CLEARTYPE_QUALITY would give 212).
    e->font = CreateFontA(height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Trebuchet MS");
    e->fontBold = CreateFontA(height, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Trebuchet MS");

    HGDIOBJ old = SelectObject(screen, e->font);
    TEXTMETRICA tm{};
    GetTextMetricsA(screen, &tm);
    SelectObject(screen, old);
    ReleaseDC(nullptr, screen);

    // Matches SCI_TEXTHEIGHT = 18 logical px for Trebuchet MS 10 pt.
    e->lineH = tm.tmHeight + tm.tmExternalLeading;
    if (e->lineH < 18) e->lineH = 18;
    e->fontAscent = tm.tmAscent;
    e->vis.push_back({ 0, 0 });
}

void EditorApplySettingsImpl(Editor* e, bool wordWrap) {
    e->wrap = wordWrap;
    e->desiredX = -1;
    e->stylesDirty = true;
    Relayout(e);
}

void MoveCaretHorizontal(Editor* e, int dir, bool extend, bool byWord) {
    size_t off = e->caret;
    if (!extend && e->caret != e->anchor) {
        if (dir < 0) off = std::min(e->caret, e->anchor);
        else off = std::max(e->caret, e->anchor);
    } else if (dir < 0) {
        if (byWord) off = PrevWord(e, off);
        else if (off > 0) --off;
    } else {
        if (byWord) off = NextWord(e, off);
        else if (off < e->text.size()) ++off;
    }
    MoveCaretTo(e, off, extend);
}

LRESULT OnKeyDown(Editor* e, WPARAM vk) {
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    switch (vk) {
    case VK_LEFT:  MoveCaretHorizontal(e, -1, shift, ctrl); return 0;
    case VK_RIGHT: MoveCaretHorizontal(e, +1, shift, ctrl); return 0;
    case VK_UP:    MoveVertical(e, -1, shift); return 0;
    case VK_DOWN:  MoveVertical(e, +1, shift); return 0;
    case VK_HOME:
        if (ctrl) MoveCaretTo(e, 0, shift);
        else MoveCaretTo(e, LineStartOf(e, e->caret), shift);
        return 0;
    case VK_END:
        if (ctrl) MoveCaretTo(e, e->text.size(), shift);
        else MoveCaretTo(e, LineEndOf(e, e->caret), shift);
        return 0;
    case VK_PRIOR: { // Page Up
        int vi = FindVisual(e, e->caret);
        int page = std::max(1, ClientHeight(e) / e->lineH - 1);
        int target = std::max(0, vi - page);
        MoveCaretTo(e, e->vis[target].start, shift);
        return 0;
    }
    case VK_NEXT: { // Page Down
        int vi = FindVisual(e, e->caret);
        int page = std::max(1, ClientHeight(e) / e->lineH - 1);
        int target = std::min(static_cast<int>(e->vis.size()) - 1, vi + page);
        MoveCaretTo(e, e->vis[target].start, shift);
        return 0;
    }
    case VK_DELETE:
        if (e->caret != e->anchor) {
            DeleteSelection(e);
        } else if (e->caret < e->text.size()) {
            e->text.erase(e->caret, 1);
            OnTextChanged(e);
        }
        ResetBlink(e);
        Relayout(e);
        EnsureCaretVisible(e);
        Relayout(e);
        return 0;
    case 'A':
        if (ctrl) {
            e->anchor = 0;
            e->caret = e->text.size();
            EnsureCaretVisible(e);
            ResetBlink(e);
            Relayout(e);
            return 0;
        }
        break;
    case 'C':
        if (ctrl) { CopySelection(e, false); return 0; }
        break;
    case 'X':
        if (ctrl) { CopySelection(e, true); return 0; }
        break;
    case 'V':
        if (ctrl) { PasteClipboard(e); return 0; }
        break;
    default:
        break;
    }
    return 0;
}

LRESULT OnChar(Editor* e, WPARAM ch) {
    if (ch == 8) {
        if (e->caret != e->anchor) {
            DeleteSelection(e);
        } else if (e->caret > 0) {
            e->text.erase(e->caret - 1, 1);
            --e->caret;
            e->anchor = e->caret;
            OnTextChanged(e);
        }
        ResetBlink(e);
        Relayout(e);
        EnsureCaretVisible(e);
        Relayout(e);
        return 0;
    }
    if (ch == 13) {
        ReplaceSelection(e, "\n");
        ResetBlink(e);
        Relayout(e);
        EnsureCaretVisible(e);
        Relayout(e);
        return 0;
    }
    if (ch == 10) return 0; // second half of CRLF from some input paths
    if (ch == 9) {
        ReplaceSelection(e, "\t");
        ResetBlink(e);
        Relayout(e);
        EnsureCaretVisible(e);
        Relayout(e);
        return 0;
    }
    if (ch < 32 || ch == 127) return 0;
    std::string s(1, static_cast<char>(ch));
    ReplaceSelection(e, s);
    ResetBlink(e);
    Relayout(e);
    EnsureCaretVisible(e);
    Relayout(e);
    return 0;
}

void OnVScroll(Editor* e, WPARAM wParam) {
    RECT rc;
    GetClientRect(e->hwnd, &rc);
    const int pageLines = std::max(1, static_cast<int>(rc.bottom) / e->lineH);
    const int maxFirst = std::max(0, static_cast<int>(e->vis.size()) - pageLines);
    int first = e->scrollY / e->lineH;
    int n = first;
    switch (LOWORD(wParam)) {
    case SB_LINEUP: n = first - 1; break;
    case SB_LINEDOWN: n = first + 1; break;
    case SB_PAGEUP: n = first - std::max(1, pageLines - 1); break;
    case SB_PAGEDOWN: n = first + std::max(1, pageLines - 1); break;
    case SB_TOP: n = 0; break;
    case SB_BOTTOM: n = maxFirst; break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: {
        SCROLLINFO si;
        ZeroMemory(&si, sizeof(si));
        si.cbSize = sizeof(si);
        si.fMask = SIF_TRACKPOS;
        GetScrollInfo(e->hwnd, SB_VERT, &si);
        n = si.nTrackPos;
        break;
    }
    default: return;
    }
    if (n < 0) n = 0;
    if (n > maxFirst) n = maxFirst;
    e->scrollY = n * e->lineH;
    Relayout(e);
}

void OnHScroll(Editor* e, WPARAM wParam) {
    RECT rc;
    GetClientRect(e->hwnd, &rc);
    const int viewW = std::max(20, static_cast<int>(rc.right) - kMarginWidth);
    int maxW = 0;
    {
        HDC hdc = GetDC(e->hwnd);
        for (const VisLine& vl : e->vis) {
            int w = MeasureLineWidth(hdc, e, vl.start, vl.end);
            if (w > maxW) maxW = w;
        }
        ReleaseDC(e->hwnd, hdc);
    }
    const int maxX = std::max(0, maxW - viewW);
    int n = e->scrollX;
    switch (LOWORD(wParam)) {
    case SB_LINELEFT: n -= 20; break;
    case SB_LINERIGHT: n += 20; break;
    case SB_PAGELEFT: n -= std::max(20, viewW - 20); break;
    case SB_PAGERIGHT: n += std::max(20, viewW - 20); break;
    case SB_LEFT: n = 0; break;
    case SB_RIGHT: n = maxX; break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: {
        SCROLLINFO si;
        ZeroMemory(&si, sizeof(si));
        si.cbSize = sizeof(si);
        si.fMask = SIF_TRACKPOS;
        GetScrollInfo(e->hwnd, SB_HORZ, &si);
        n = si.nTrackPos;
        break;
    }
    default: return;
    }
    if (n < 0) n = 0;
    if (n > maxX) n = maxX;
    e->scrollX = n;
    Relayout(e);
}

LRESULT CALLBACK EditorProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        Editor* e = new Editor();
        e->hwnd = hwnd;
        SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(e));
        InitEditor(e);
        return TRUE;
    }

    Editor* e = reinterpret_cast<Editor*>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));
    if (!e) return DefWindowProcA(hwnd, msg, wParam, lParam);

    // --- Messages used by RC7 to talk to the Scintilla control ---------------
    if (msg == 0x885) { // SCI_SETTEXT
        SetEditorText(e, reinterpret_cast<const char*>(lParam));
        return 0;
    }
    if (msg == 0x886) { // SCI_GETTEXT
        std::string s = ToCRLF(e->text);
        int cap = static_cast<int>(wParam);
        char* out = reinterpret_cast<char*>(lParam);
        if (out && cap > 0) {
            int len = std::min<int>(static_cast<int>(s.size()), cap - 1);
            std::memcpy(out, s.data(), static_cast<size_t>(len));
            out[len] = '\0';
            return len;
        }
        return 0;
    }
    if (msg == 0x8dc) { // SCI_SETWRAPMODE
        e->wrap = (wParam != 0);
        e->scrollX = 0;
        Relayout(e);
        EnsureCaretVisible(e);
        Relayout(e);
        return 0;
    }
    if (msg == 0x866) { // SCI_GETLINECOUNT (2154) - useful for diagnostics
        return static_cast<LRESULT>(e->lineStarts.size());
    }
    if (msg == 0x868) { // SCI_GETFIRSTVISIBLELINE (2152)
        return e->scrollY / e->lineH;
    }
    // Other Scintilla setup messages (styles, lexer, selection modes) have no
    // visual effect in this self-contained editor; accept them silently.
    if (msg >= 0x800 && msg <= 0x9ff) return 0;

    if (msg == WM_CREATE) {
        // The original Scintilla hides both native scrollbars during setup; they
        // appear only when the content overflows (see Relayout).
        ShowScrollBar(hwnd, SB_BOTH, FALSE);
        e->needV = false;
        e->needH = false;
        return 0;
    }
    if (msg == WM_SIZE) {
        if (!e->updating) {
            Relayout(e);
        }
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        PaintEditor(e, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_SETFOCUS) {
        e->focused = true;
        ResetBlink(e);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    if (msg == WM_KILLFOCUS) {
        e->focused = false;
        e->mouseDown = false;
        KillTimer(hwnd, kCaretTimer);
        e->caretOn = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    if (msg == WM_TIMER && wParam == kCaretTimer) {
        e->caretOn = !e->caretOn;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    if (msg == WM_SETCURSOR) {
        if (LOWORD(lParam) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            RECT rc;
            GetClientRect(hwnd, &rc);
            if (pt.x >= kMarginWidth - e->scrollX && pt.x < rc.right) {
                SetCursor(LoadCursorA(nullptr, IDC_IBEAM));
            } else {
                SetCursor(LoadCursorA(nullptr, IDC_ARROW));
            }
            return TRUE;
        }
        return DefWindowProcA(hwnd, msg, wParam, lParam);
    }
    if (msg == WM_GETDLGCODE) {
        return DLGC_WANTALLKEYS | DLGC_WANTARROWS | DLGC_WANTCHARS | DLGC_WANTTAB;
    }
    if (msg == WM_LBUTTONDOWN) {
        SetFocus(hwnd);
        SetCapture(hwnd);
        e->mouseDown = true;
        int x = static_cast<short>(LOWORD(lParam));
        int y = static_cast<short>(HIWORD(lParam));
        size_t pos = static_cast<size_t>(HitTest(e, x, y));
        bool shift = (wParam & MK_SHIFT) != 0;
        if (!shift) e->anchor = pos;
        e->caret = pos;
        e->desiredX = -1;
        ResetBlink(e);
        Relayout(e);
        return 0;
    }
    if (msg == WM_MOUSEMOVE) {
        if (e->mouseDown) {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            size_t pos = static_cast<size_t>(HitTest(e, x, y));
            e->caret = pos;
            e->desiredX = -1;
            ResetBlink(e);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    if (msg == WM_LBUTTONUP) {
        if (e->mouseDown) {
            e->mouseDown = false;
            ReleaseCapture();
        }
        return 0;
    }
    if (msg == WM_MOUSEWHEEL) {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        int steps = delta / WHEEL_DELTA;
        if (GetKeyState(VK_SHIFT) & 0x8000) {
            e->scrollX -= steps * 3 * 20;
            Relayout(e);
        } else {
            int first = e->scrollY / e->lineH - steps * 3;
            e->scrollY = std::max(0, first) * e->lineH;
            Relayout(e);
        }
        return 0;
    }
    if (msg == WM_VSCROLL) {
        OnVScroll(e, wParam);
        return 0;
    }
    if (msg == WM_HSCROLL) {
        OnHScroll(e, wParam);
        return 0;
    }
    if (msg == WM_KEYDOWN) {
        return OnKeyDown(e, wParam);
    }
    if (msg == WM_CHAR) {
        return OnChar(e, wParam);
    }
    if (msg == WM_PASTE) {
        PasteClipboard(e);
        return 0;
    }
    if (msg == WM_COPY) {
        CopySelection(e, false);
        return 0;
    }
    if (msg == WM_CUT) {
        CopySelection(e, true);
        return 0;
    }
    if (msg == WM_CLEAR) {
        DeleteSelection(e);
        Relayout(e);
        return 0;
    }
    if (msg == WM_SETTEXT) {
        SetEditorText(e, reinterpret_cast<const char*>(lParam));
        return TRUE;
    }
    if (msg == WM_GETTEXT) {
        std::string s = ToCRLF(e->text);
        int cap = static_cast<int>(wParam);
        char* out = reinterpret_cast<char*>(lParam);
        if (out && cap > 0) {
            int len = std::min<int>(static_cast<int>(s.size()), cap - 1);
            std::memcpy(out, s.data(), static_cast<size_t>(len));
            out[len] = '\0';
            return len;
        }
        return 0;
    }
    if (msg == WM_GETTEXTLENGTH) {
        std::string s = ToCRLF(e->text);
        return static_cast<LRESULT>(s.size());
    }
    if (msg == WM_NCDESTROY) {
        KillTimer(hwnd, kCaretTimer);
        SetWindowLongPtrA(hwnd, GWLP_USERDATA, 0);
        delete e;
        return DefWindowProcA(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

} // namespace

void RegisterScintillaClass(HINSTANCE hInst) {
    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = EditorProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = nullptr;
    wc.hCursor = LoadCursorA(nullptr, IDC_IBEAM);
    wc.hbrBackground = nullptr;
    wc.lpszMenuName = nullptr;
    wc.lpszClassName = "Scintilla";
    wc.hIconSm = nullptr;
    RegisterClassExA(&wc);
}

void EditorApplySettings(HWND editor, bool wordWrap) {
    Editor* e = reinterpret_cast<Editor*>(GetWindowLongPtrA(editor, GWLP_USERDATA));
    if (e) EditorApplySettingsImpl(e, wordWrap);
}
