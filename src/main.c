/* main.c — SimpleTodo 待办清单（纯 Win32，无外部依赖）
 *
 * 功能：
 *  - 主界面：checkList + 添加按钮（极简）
 *  - 勾选后加删除线并置灰，不消失
 *  - 双击（或右键菜单）打开详情：详细描述 + 多条本地文件/文件夹链接
 *  - 链接单击即用系统默认方式打开；右键菜单可移除
 *  - 关闭窗口 = 隐藏到系统托盘，托盘右键可退出，长期后台运行
 *  - 单实例；数据存于 %APPDATA%\SimpleTodo\todos.txt（UTF-8 纯文本）
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <objbase.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "store.h"

#ifndef GET_X_LPARAM
#define GET_X_LPARAM(lp)  ((int)(short)LOWORD(lp))
#define GET_Y_LPARAM(lp)  ((int)(short)HIWORD(lp))
#endif
#define GET_WHEEL_DELTA(lp) ((short)HIWORD(lp))

/* ---------- 常量 ---------- */
#define APP_CLASS        L"SimpleTodoMainWnd"
#define LINKVIEW_CLASS   L"SimpleTodoLinkView"
#define APP_TITLE        L"待办清单"
#define DATA_FILE        L"todo.md"        /* 数据文件（Markdown） */
#define LEGACY_FILE      L"todos.txt"      /* 旧版格式，首次运行时自动迁移 */
#define WM_APP_TRAY      (WM_APP + 1)
#define WM_APP_SHOW      (WM_APP + 2)

#define IDC_LIST        1001
#define IDC_BTN_ADD     1002
#define IDC_EMPTY       1003
#define IDC_HINT        1004

#define IDM_EDIT        2001
#define IDM_DETAIL      2002
#define IDM_DELETE      2003
#define IDM_TRAY_SHOW   2101
#define IDM_TRAY_EXIT   2102

#define IDC_ADD_EDIT     2201

#define IDC_HDR          2301
#define IDC_DESC_EDIT    2302
#define IDC_LINKVIEW     2303
#define IDC_BTN_ADDFILE  2304
#define IDC_BTN_ADDFOLDER 2305

/* LinkView 自定义控件消息 */
#define LM_ADDLINK   (WM_USER + 1)  /* lParam = wchar_t*（控件内部复制） */
#define LM_CLEAR     (WM_USER + 2)
#define LM_COUNT     (WM_USER + 3)
#define LM_GETLINK   (WM_USER + 4)  /* wParam = index -> wchar_t* */

/* ---------- 全局 ---------- */
static HINSTANCE g_hi;
static HWND g_main, g_list, g_btn_add, g_hint, g_empty;
static HFONT g_font, g_font_strike;
static UINT g_dpi = 96;
static Store g_store;
static int g_pos[4] = { -1, -1, -1, -1 };   /* 窗口位置（持久化） */
static BOOL g_loading = FALSE;
static char g_data_path[1024];               /* UTF-8 数据文件路径（todo.md） */
static char g_legacy_path[1024];             /* 旧版数据文件路径（todos.txt，迁移用） */
static UINT g_msg_taskbar_created = 0;
static wchar_t g_dlgtext[512];               /* 添加/编辑对话框的文本缓冲 */
static wchar_t g_dlg_title[128];             /* 添加/编辑对话框的标题 */

/* ---------- UTF-8 <-> UTF-16 ---------- */
static wchar_t *u2w(const char *s)
{
    if (!s) s = "";
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static char *w2u(const wchar_t *s)
{
    if (!s) s = L"";
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL);
    if (n <= 0) return NULL;
    char *c = (char *)malloc((size_t)n);
    if (!c) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, s, -1, c, n, NULL, NULL);
    return c;
}

static wchar_t *xwcsdup(const wchar_t *s)
{
    size_t n = (wcslen(s) + 1) * sizeof(wchar_t);
    wchar_t *p = (wchar_t *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

/* ---------- DPI / 字体 ---------- */
static void make_fonts(void)
{
    int h = -MulDiv(10, (int)g_dpi, 72);
    if (g_font) DeleteObject(g_font);
    if (g_font_strike) DeleteObject(g_font_strike);
    g_font = CreateFontW(h, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                         L"Microsoft YaHei UI");
    g_font_strike = CreateFontW(h, 0, 0, 0, FW_NORMAL, FALSE, FALSE, TRUE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                                L"Microsoft YaHei UI");
}

/* ---------- 内存对话框模板构建器 ---------- */
typedef struct {
    unsigned char *p;
    size_t len, cap;
} BUF;

static void buf_put(BUF *b, const void *d, size_t n)
{
    if (b->len + n > b->cap) {
        b->cap = (b->len + n + 255) & ~(size_t)255;
        b->p = (unsigned char *)realloc(b->p, b->cap);
    }
    memcpy(b->p + b->len, d, n);
    b->len += n;
}
static void buf_align(BUF *b) { while (b->len & 3) { unsigned char z = 0; buf_put(b, &z, 1); } }
static void buf_word(BUF *b, WORD v)  { buf_put(b, &v, 2); }
static void buf_dword(BUF *b, DWORD v){ buf_put(b, &v, 4); }
static void buf_wstr(BUF *b, const wchar_t *s){ buf_put(b, s, (wcslen(s) + 1) * sizeof(wchar_t)); }

/* 写入一个控件项（class/title 均用字符串，title 为 NULL 表示无文本） */
static void dlg_item(BUF *b, DWORD style, DWORD ex,
                     short x, short y, short cx, short cy, WORD id,
                     const wchar_t *cls, const wchar_t *title)
{
    buf_align(b);
    buf_dword(b, style);
    buf_dword(b, ex);
    buf_word(b, (WORD)x); buf_word(b, (WORD)y);
    buf_word(b, (WORD)cx); buf_word(b, (WORD)cy);
    buf_word(b, id);
    buf_wstr(b, cls);
    if (title) buf_wstr(b, title); else buf_word(b, 0);
    buf_word(b, 0); /* 创建数据长度 = 0 */
}

/* 对话框头（DS_SETFONT） */
static void dlg_begin(BUF *b, const wchar_t *title, short w, short h, WORD nitems)
{
    buf_align(b);
    buf_dword(b, WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME |
                 DS_CENTER | DS_SETFONT);
    buf_dword(b, WS_EX_DLGMODALFRAME);
    buf_word(b, nitems);
    buf_word(b, (WORD)8); buf_word(b, (WORD)10);   /* x, y（DS_CENTER 时忽略） */
    buf_word(b, (WORD)w); buf_word(b, (WORD)h);
    buf_word(b, 0);        /* 无菜单 */
    buf_word(b, 0);        /* 默认对话框类 */
    buf_wstr(b, title);
    buf_word(b, 9);        /* 字号 9pt（DPI 自动缩放） */
    buf_word(b, 400);      /* weight */
    buf_put(b, (BYTE[]){ 0, 1 }, 2); /* italic=0, charset=DEFAULT_CHARSET */
    buf_wstr(b, L"Microsoft YaHei UI");
}

#define DSHOP (WS_CHILD | WS_VISIBLE)

/* 添加/编辑任务对话框：一个输入框 + 确定/取消（标题取自 g_dlg_title） */
static void *build_add_tpl(int *out_size)
{
    BUF b = { 0 };
    dlg_begin(&b, g_dlg_title, 240, 54, 4);
    dlg_item(&b, DSHOP, 0, 10, 12, 50, 10, 2000, L"Static", L"待办内容：");
    dlg_item(&b, DSHOP | WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE,
             64, 10, 168, 12, IDC_ADD_EDIT, L"Edit", NULL);
    dlg_item(&b, DSHOP | WS_TABSTOP | BS_DEFPUSHBUTTON, 0,
             112, 32, 58, 14, IDOK, L"Button", L"添加");
    dlg_item(&b, DSHOP | WS_TABSTOP | BS_PUSHBUTTON, 0,
             176, 32, 56, 14, IDCANCEL, L"Button", L"取消");
    *out_size = (int)b.len;
    return b.p;
}

/* 详情对话框 */
static void *build_detail_tpl(int *out_size)
{
    BUF b = { 0 };
    dlg_begin(&b, L"任务详情", 380, 336, 8);
    dlg_item(&b, DSHOP | SS_ENDELLIPSIS, 0, 8, 9, 364, 12, IDC_HDR, L"Static", NULL);
    dlg_item(&b, DSHOP, 0, 8, 26, 120, 10, 2300, L"Static", L"详细描述：");
    dlg_item(&b, DSHOP | WS_TABSTOP | WS_VSCROLL | ES_LEFT | ES_MULTILINE |
             ES_AUTOVSCROLL | ES_WANTRETURN, WS_EX_CLIENTEDGE,
             8, 38, 364, 116, IDC_DESC_EDIT, L"Edit", NULL);
    dlg_item(&b, DSHOP, 0, 8, 160, 364, 10, 2306, L"Static",
             L"资料链接（单击打开 · 右键可移除）：");
    dlg_item(&b, DSHOP | WS_VSCROLL, WS_EX_CLIENTEDGE,
             8, 172, 364, 110, IDC_LINKVIEW, LINKVIEW_CLASS, NULL);
    dlg_item(&b, DSHOP | WS_TABSTOP | BS_PUSHBUTTON, 0,
             8, 290, 86, 14, IDC_BTN_ADDFILE, L"Button", L"添加文件…");
    dlg_item(&b, DSHOP | WS_TABSTOP | BS_PUSHBUTTON, 0,
             98, 290, 86, 14, IDC_BTN_ADDFOLDER, L"Button", L"添加文件夹…");
    dlg_item(&b, DSHOP | WS_TABSTOP | BS_DEFPUSHBUTTON, 0,
             252, 290, 60, 14, IDOK, L"Button", L"保存");
    dlg_item(&b, DSHOP | WS_TABSTOP | BS_PUSHBUTTON, 0,
             316, 290, 56, 14, IDCANCEL, L"Button", L"取消");
    *out_size = (int)b.len;
    return b.p;
}

/* ---------- LinkView 自定义控件：链接列表 ----------
 * 单击某行 => 用系统默认方式打开路径；右键 => 打开/移除菜单。
 */
typedef struct {
    wchar_t **items;
    int n, cap;
    int hover;      /* 悬停行索引，-1 无 */
    int scroll;     /* 像素 */
    int line_h;
    int tracking;   /* TrackMouseEvent */
    HFONT font;
} LINKS;

static void links_line_height(HWND h, LINKS *d)
{
    HDC dc = GetDC(h);
    HFONT of = (HFONT)SelectObject(dc, d->font ? d->font : GetStockObject(DEFAULT_GUI_FONT));
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    d->line_h = tm.tmHeight + 10;
    SelectObject(dc, of);
    ReleaseDC(h, dc);
}

static void links_update_scroll(HWND h, LINKS *d)
{
    RECT rc;
    GetClientRect(h, &rc);
    int total = d->n * d->line_h;
    if (total <= rc.bottom && d->scroll) d->scroll = 0;
    else if (total > rc.bottom && d->scroll > total - rc.bottom)
        d->scroll = total - rc.bottom;
    if (d->scroll < 0) d->scroll = 0;

    SCROLLINFO si;
    memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = total;
    si.nPage = (UINT)rc.bottom;
    si.nPos = d->scroll;
    SetScrollInfo(h, SB_VERT, &si, TRUE);
}

static void links_invalidate_row(HWND h, LINKS *d, int i)
{
    RECT rc;
    GetClientRect(h, &rc);
    int y = i * d->line_h - d->scroll;
    RECT r = { 0, y, rc.right, y + d->line_h };
    InvalidateRect(h, &r, FALSE);
}

static int links_hit(HWND h, LINKS *d, int x, int y)
{
    RECT rc;
    GetClientRect(h, &rc);
    if (x < 0 || x > rc.right) return -1;
    int i = (y + d->scroll) / d->line_h;
    return (i >= 0 && i < d->n) ? i : -1;
}

static void links_open(HWND h, const wchar_t *path)
{
    /* 打开前检查路径是否还存在，给出更友好的错误 */
    DWORD attr = GetFileAttributesW(path);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(h, L"无法打开：该路径不存在或已被移动。", L"提示", MB_OK | MB_ICONWARNING);
        return;
    }
    HINSTANCE r = ShellExecuteW(h, L"open", path, NULL, NULL, SW_SHOWNORMAL);
    if ((INT_PTR)r <= 32)
        MessageBoxW(h, L"无法打开该路径。", L"错误", MB_OK | MB_ICONERROR);
}

static void links_clear(LINKS *d)
{
    for (int i = 0; i < d->n; i++) free(d->items[i]);
    d->n = 0;
}

static void links_add(HWND h, LINKS *d, const wchar_t *path)
{
    if (d->n >= d->cap) {
        int nc = d->cap ? d->cap * 2 : 8;
        wchar_t **ni = (wchar_t **)realloc(d->items, (size_t)nc * sizeof(wchar_t *));
        if (!ni) return;
        d->items = ni;
        d->cap = nc;
    }
    d->items[d->n++] = xwcsdup(path);
    links_update_scroll(h, d);
    InvalidateRect(h, NULL, FALSE);
}

static LRESULT CALLBACK LinkViewProc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    LINKS *d = (LINKS *)GetWindowLongPtrW(h, 0);

    switch (m) {
    case WM_CREATE: {
        d = (LINKS *)calloc(1, sizeof(LINKS));
        if (!d) return -1;
        d->hover = -1;
        links_line_height(h, d);
        SetWindowLongPtrW(h, 0, (LONG_PTR)d);
        return 0;
    }
    case WM_SETFONT: {
        d->font = (HFONT)wp;
        links_line_height(h, d);
        links_update_scroll(h, d);
        InvalidateRect(h, NULL, TRUE);
        return 0;
    }
    case WM_GETFONT:
        return (LRESULT)d->font;

    case LM_ADDLINK:
        links_add(h, d, (const wchar_t *)lp);
        return 0;
    case LM_CLEAR:
        links_clear(d);
        links_update_scroll(h, d);
        InvalidateRect(h, NULL, TRUE);
        return 0;
    case LM_COUNT:
        return d->n;
    case LM_GETLINK:
        return ((int)wp >= 0 && (int)wp < d->n) ? (LRESULT)d->items[wp] : 0;

    case WM_SIZE:
        links_update_scroll(h, d);
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        HFONT of = (HFONT)SelectObject(dc, d->font ? d->font : GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc, TRANSPARENT);
        for (int i = 0; i < d->n; i++) {
            int y = i * d->line_h - d->scroll;
            if (y + d->line_h < rc.top || y > rc.bottom) continue;
            COLORREF col = (i == d->hover) ? RGB(0, 80, 180) : RGB(0, 102, 204);
            if (i == d->hover) {
                RECT rb = { 0, y, rc.right, y + d->line_h };
                HBRUSH b = CreateSolidBrush(RGB(228, 240, 255));
                FillRect(dc, &rb, b);
                DeleteObject(b);
            }
            SetTextColor(dc, col);
            RECT rt = { 6, y, rc.right - 6, y + d->line_h };
            DrawTextW(dc, d->items[i], -1, &rt,
                      DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            /* 下划线 */
            SIZE sz;
            int len = (int)wcslen(d->items[i]);
            GetTextExtentPoint32W(dc, d->items[i], len, &sz);
            int maxw = rc.right - 6 - 6 - 2;
            if (sz.cx > maxw) sz.cx = maxw;
            HPEN pen = CreatePen(PS_SOLID, 1, col);
            HPEN op = (HPEN)SelectObject(dc, pen);
            int uy = y + d->line_h / 2 + sz.cy / 2 + 1;
            MoveToEx(dc, 6, uy, NULL);
            LineTo(dc, 6 + sz.cx, uy);
            SelectObject(dc, op);
            DeleteObject(pen);
        }
        SelectObject(dc, of);
        EndPaint(h, &ps);
        return 0;
    }

    case WM_MOUSEMOVE: {
        int i = links_hit(h, d, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (i != d->hover) {
            int old = d->hover;
            d->hover = i;
            if (old >= 0) links_invalidate_row(h, d, old);
            if (i >= 0) links_invalidate_row(h, d, i);
            UpdateWindow(h);
        }
        if (!d->tracking) {
            TRACKMOUSEEVENT t;
            memset(&t, 0, sizeof(t));
            t.cbSize = sizeof(t);
            t.dwFlags = TME_LEAVE;
            t.hwndTrack = h;
            TrackMouseEvent(&t);
            d->tracking = 1;
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        d->tracking = 0;
        if (d->hover >= 0) {
            int old = d->hover;
            d->hover = -1;
            links_invalidate_row(h, d, old);
        }
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursorW(NULL, d->hover >= 0 ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;

    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        int i = links_hit(h, d, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (i >= 0) links_open(h, d->items[i]);
        return 0;
    }

    case WM_RBUTTONUP: {
        int i = links_hit(h, d, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (i < 0) return 0;
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, L"打开");
        AppendMenuW(menu, MF_STRING, 2, L"移除该链接");
        POINT pt;
        GetCursorPos(&pt);
        SetForegroundWindow(h);
        int cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                   pt.x, pt.y, h, NULL);
        DestroyMenu(menu);
        if (cmd == 1) {
            links_open(h, d->items[i]);
        } else if (cmd == 2) {
            free(d->items[i]);
            memmove(&d->items[i], &d->items[i + 1],
                    (size_t)(d->n - i - 1) * sizeof(wchar_t *));
            d->n--;
            d->hover = -1;
            links_update_scroll(h, d);
            InvalidateRect(h, NULL, FALSE);
        }
        PostMessageW(h, WM_NULL, 0, 0);
        return 0;
    }

    case WM_VSCROLL: {
        RECT rc;
        GetClientRect(h, &rc);
        int total = d->n * d->line_h;
        int old = d->scroll;
        switch (LOWORD(wp)) {
        case SB_LINEUP:    d->scroll -= d->line_h; break;
        case SB_LINEDOWN:  d->scroll += d->line_h; break;
        case SB_PAGEUP:    d->scroll -= rc.bottom; break;
        case SB_PAGEDOWN:  d->scroll += rc.bottom; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: d->scroll = HIWORD(wp); break;
        default: return 0;
        }
        if (d->scroll < 0) d->scroll = 0;
        if (total > rc.bottom && d->scroll > total - rc.bottom) d->scroll = total - rc.bottom;
        if (d->scroll != old) {
            SCROLLINFO si;
            memset(&si, 0, sizeof(si));
            si.cbSize = sizeof(si);
            si.fMask = SIF_POS;
            si.nPos = d->scroll;
            SetScrollInfo(h, SB_VERT, &si, TRUE);
            InvalidateRect(h, NULL, FALSE);
        }
        return 0;
    }

    case WM_MOUSEWHEEL: {
        RECT rc;
        GetClientRect(h, &rc);
        int delta = GET_WHEEL_DELTA(lp) > 0 ? -d->line_h * 3 : d->line_h * 3;
        int total = d->n * d->line_h;
        int old = d->scroll;
        d->scroll += delta;
        if (d->scroll < 0) d->scroll = 0;
        if (total > rc.bottom && d->scroll > total - rc.bottom) d->scroll = total - rc.bottom;
        if (d->scroll != old) {
            SCROLLINFO si;
            memset(&si, 0, sizeof(si));
            si.cbSize = sizeof(si);
            si.fMask = SIF_POS;
            si.nPos = d->scroll;
            SetScrollInfo(h, SB_VERT, &si, TRUE);
            InvalidateRect(h, NULL, FALSE);
        }
        return 0;
    }

    case WM_NCDESTROY:
        if (d) {
            links_clear(d);
            free(d->items);
            free(d);
            SetWindowLongPtrW(h, 0, 0);
        }
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static void register_link_view(void)
{
    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = LinkViewProc;
    wc.hInstance = g_hi;
    wc.lpszClassName = LINKVIEW_CLASS;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.cbWndExtra = sizeof(LONG_PTR);
    RegisterClassW(&wc);
}

/* ---------- 文件/文件夹选择（IFileDialog） ---------- */
static wchar_t *pick_path(HWND owner, int folder)
{
    wchar_t *result = NULL;
    IFileDialog *fd = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IFileDialog, (void **)&fd);
    if (FAILED(hr)) return NULL;

    DWORD opts = 0;
    IFileDialog_GetOptions(fd, &opts);
    IFileDialog_SetOptions(fd, opts | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : 0));
    IFileDialog_SetTitle(fd, folder ? L"选择文件夹" : L"选择文件");

    if (SUCCEEDED(IFileDialog_Show(fd, owner))) {
        IShellItem *si = NULL;
        if (SUCCEEDED(IFileDialog_GetResult(fd, &si)) && si) {
            PWSTR p = NULL;
            if (SUCCEEDED(IShellItem_GetDisplayName(si, SIGDN_FILESYSPATH, &p)) && p) {
                result = xwcsdup(p);
                CoTaskMemFree(p);
            }
            IShellItem_Release(si);
        }
    }
    IFileDialog_Release(fd);
    return result;
}

/* ---------- 添加 / 编辑任务对话框 ---------- */
static INT_PTR CALLBACK AddDlgProc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    (void)lp;
    switch (m) {
    case WM_INITDIALOG:
        SendDlgItemMessageW(h, IDC_ADD_EDIT, EM_LIMITTEXT, 500, 0);
        SetDlgItemTextW(h, IDC_ADD_EDIT, g_dlgtext);
        SetFocus(GetDlgItem(h, IDC_ADD_EDIT));
        return FALSE;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDOK:
            GetDlgItemTextW(h, IDC_ADD_EDIT, g_dlgtext, 512);
            EndDialog(h, IDOK);
            return TRUE;
        case IDCANCEL:
            g_dlgtext[0] = 0;
            EndDialog(h, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

/* 弹出输入对话框；成功且非空返回 TRUE，out 保存输入 */
static int prompt_text(const wchar_t *title, const wchar_t *init, wchar_t *out)
{
    if (init) { wcsncpy(g_dlgtext, init, 511); g_dlgtext[511] = 0; }
    else g_dlgtext[0] = 0;
    wcsncpy(g_dlg_title, title, 127);
    g_dlg_title[127] = 0;

    int size = 0;
    void *tpl = build_add_tpl(&size);
    int r = DialogBoxIndirectParamW(g_hi, (LPCDLGTEMPLATEW)tpl, g_main, AddDlgProc, 0);
    free(tpl);
    wcscpy(out, g_dlgtext);
    return r == IDOK && out[0];
}

/* ---------- 详情对话框 ---------- */
static INT_PTR CALLBACK DetailDlgProc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    (void)wp;
    switch (m) {
    case WM_INITDIALOG: {
        int idx = (int)(INT_PTR)lp;
        SetWindowLongPtrW(h, DWLP_USER, (LONG_PTR)idx);
        Todo *t = &g_store.items[idx];

        wchar_t *w = u2w(t->text);
        SetDlgItemTextW(h, IDC_HDR, w ? w : L"");
        free(w);
        if (t->desc) {
            wchar_t *d = u2w(t->desc);
            SetDlgItemTextW(h, IDC_DESC_EDIT, d ? d : L"");
            free(d);
        }
        HWND lv = GetDlgItem(h, IDC_LINKVIEW);
        SendMessageW(lv, LM_CLEAR, 0, 0);
        for (int i = 0; i < t->nlinks; i++) {
            wchar_t *p = u2w(t->links[i]);
            if (p) {
                SendMessageW(lv, LM_ADDLINK, 0, (LPARAM)p);
                free(p);
            }
        }
        SetFocus(GetDlgItem(h, IDC_DESC_EDIT));
        return FALSE;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_BTN_ADDFILE:
        case IDC_BTN_ADDFOLDER: {
            wchar_t *p = pick_path(h, LOWORD(wp) == IDC_BTN_ADDFOLDER);
            if (p) {
                SendMessageW(GetDlgItem(h, IDC_LINKVIEW), LM_ADDLINK, 0, (LPARAM)p);
                free(p);
            }
            return TRUE;
        }
        case IDOK: {
            int idx = (int)(INT_PTR)GetWindowLongPtrW(h, DWLP_USER);
            Todo *t = &g_store.items[idx];

            /* 详细描述 */
            int len = GetWindowTextLengthW(GetDlgItem(h, IDC_DESC_EDIT));
            free(t->desc);
            t->desc = NULL;
            if (len > 0) {
                wchar_t *w = (wchar_t *)malloc(((size_t)len + 1) * sizeof(wchar_t));
                if (w) {
                    GetWindowTextW(GetDlgItem(h, IDC_DESC_EDIT), w, len + 1);
                    t->desc = w2u(w);
                    free(w);
                }
            }
            /* 链接：以控件中的列表为准 */
            for (int i = 0; i < t->nlinks; i++) free(t->links[i]);
            t->nlinks = 0;
            HWND lv = GetDlgItem(h, IDC_LINKVIEW);
            int cnt = (int)SendMessageW(lv, LM_COUNT, 0, 0);
            for (int i = 0; i < cnt; i++) {
                wchar_t *p = (wchar_t *)SendMessageW(lv, LM_GETLINK, (WPARAM)i, 0);
                if (p) {
                    char *u = w2u(p);
                    if (u) {
                        link_add(t, u);
                        free(u);
                    }
                }
            }
            if (g_data_path[0]) store_save(&g_store, g_data_path, g_pos);
            InvalidateRect(g_list, NULL, FALSE);
            EndDialog(h, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(h, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

/* ---------- 主窗口：列表操作 ---------- */
static void insert_list_item(int i)
{
    Todo *t = &g_store.items[i];
    LVITEMW it;
    memset(&it, 0, sizeof(it));
    it.mask = LVIF_TEXT | LVIF_STATE;
    it.iItem = i;
    it.stateMask = LVIS_STATEIMAGEMASK;
    it.state = INDEXTOSTATEIMAGEMASK(t->done ? 2 : 1);
    it.pszText = u2w(t->text);
    ListView_InsertItem(g_list, &it);
    free(it.pszText);
}

static void update_empty_state(void)
{
    BOOL has = g_store.n > 0;
    ShowWindow(g_list, has ? SW_SHOW : SW_HIDE);
    ShowWindow(g_empty, has ? SW_HIDE : SW_SHOW);
}

static void reload_list(void)
{
    g_loading = TRUE;
    SendMessageW(g_list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_list);
    for (int i = 0; i < g_store.n; i++) insert_list_item(i);
    SendMessageW(g_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_list, NULL, TRUE);
    g_loading = FALSE;
    update_empty_state();
}

static void save_all_pos(void)
{
    if (g_main) {
        RECT r;
        if (GetWindowRect(g_main, &r)) {
            g_pos[0] = r.left;  g_pos[1] = r.top;
            g_pos[2] = r.right - r.left;
            g_pos[3] = r.bottom - r.top;
        }
    }
    if (g_data_path[0]) store_save(&g_store, g_data_path, g_pos);
}

/* ---------- 动作 ---------- */
static void on_add(void)
{
    wchar_t out[512];
    if (!prompt_text(L"新的任务", NULL, out)) return;

    char *u = w2u(out);
    if (!u) return;
    int idx = todo_add(&g_store, u);
    free(u);
    if (idx < 0) return;

    if (!g_store.n || idx == g_store.n - 1) insert_list_item(idx);
    update_empty_state();
    ListView_EnsureVisible(g_list, idx, FALSE);
    if (g_data_path[0]) store_save(&g_store, g_data_path, g_pos);
}

static void on_edit(int idx)
{
    if (idx < 0 || idx >= g_store.n) return;
    wchar_t *init = u2w(g_store.items[idx].text);
    wchar_t out[512];
    int ok = prompt_text(L"编辑任务", init, out);
    free(init);
    if (!ok) return;

    char *u = w2u(out);
    if (!u) return;
    free(g_store.items[idx].text);
    g_store.items[idx].text = u;
    wchar_t *w = u2w(u);
    ListView_SetItemText(g_list, idx, 0, w);
    free(w);
    if (g_data_path[0]) store_save(&g_store, g_data_path, g_pos);
}

static void open_detail(int idx)
{
    if (idx < 0 || idx >= g_store.n) return;
    int size = 0;
    void *tpl = build_detail_tpl(&size);
    DialogBoxIndirectParamW(g_hi, (LPCDLGTEMPLATEW)tpl, g_main, DetailDlgProc,
                            (LPARAM)(INT_PTR)idx);
    free(tpl);
}

static void ask_delete(int idx)
{
    if (idx < 0 || idx >= g_store.n) return;
    wchar_t *w = u2w(g_store.items[idx].text);
    wchar_t msg[600];
    swprintf(msg, 600, L"确定删除“%ls”吗？", w ? w : L"");
    free(w);
    if (MessageBoxW(g_main, msg, L"删除待办", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
        return;
    todo_remove(&g_store, idx);
    reload_list();
    if (g_data_path[0]) store_save(&g_store, g_data_path, g_pos);
}

static void show_list_menu(POINT pt)
{
    int sel = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
    if (sel < 0) return;

    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, IDM_EDIT,   L"编辑任务");
    AppendMenuW(m, MF_STRING, IDM_DETAIL, L"详情…");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_DELETE, L"删除");
    int cmd = TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                               pt.x, pt.y, g_main, NULL);
    DestroyMenu(m);
    switch (cmd) {
    case IDM_EDIT:   on_edit(sel);   break;
    case IDM_DETAIL: open_detail(sel); break;
    case IDM_DELETE: ask_delete(sel); break;
    }
}

/* ---------- 托盘 ---------- */
static void tray_add(HWND hwnd)
{
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = LoadIconW(g_hi, MAKEINTRESOURCEW(1));
    if (!nid.hIcon) nid.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    wcscpy(nid.szTip, APP_TITLE);
    Shell_NotifyIconW(NIM_ADD, &nid);
}

static void tray_readd(HWND hwnd)
{
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    tray_add(hwnd);
}

static void show_main(HWND hwnd)
{
    ShowWindow(hwnd, IsIconic(hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(hwnd);
}

/* ---------- 布局 ---------- */
static void layout_main(HWND hwnd)
{
    if (!g_list) return;
    RECT rc;
    GetClientRect(hwnd, &rc);
    int w = rc.right, h = rc.bottom;
    int bar_h = MulDiv(46, (int)g_dpi, 96);

    MoveWindow(g_list, 0, 0, w, h - bar_h, TRUE);
    MoveWindow(g_empty, 0, 0, w, h - bar_h, TRUE);

    int btn_w = MulDiv(100, (int)g_dpi, 96);
    int btn_h = MulDiv(30, (int)g_dpi, 96);
    MoveWindow(g_btn_add, MulDiv(10, (int)g_dpi, 96),
               h - bar_h + (bar_h - btn_h) / 2, btn_w, btn_h, TRUE);

    int hint_w = MulDiv(300, (int)g_dpi, 96);
    int hint_h = MulDiv(18, (int)g_dpi, 96);
    MoveWindow(g_hint, w - hint_w - MulDiv(10, (int)g_dpi, 96),
               h - bar_h + (bar_h - hint_h) / 2, hint_w, hint_h, TRUE);

    int col_w = w - MulDiv(GetSystemMetrics(SM_CXVSCROLL), (int)g_dpi, 96)
                  - MulDiv(8, (int)g_dpi, 96);
    ListView_SetColumnWidth(g_list, 0, col_w > 10 ? col_w : 10);
}

/* ---------- 主窗口过程 ---------- */
static void on_create(HWND hwnd)
{
    HDC dc = GetDC(hwnd);
    g_dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(hwnd, dc);
    make_fonts();

    g_list = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, NULL,
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT |
                             LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOCOLUMNHEADER,
                             0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_LIST, g_hi, NULL);
    ListView_SetExtendedListViewStyleEx(g_list, 0,
        LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    LVCOLUMNW lc;
    memset(&lc, 0, sizeof(lc));
    lc.mask = LVCF_TEXT | LVCF_WIDTH;
    lc.pszText = (wchar_t *)L"任务";
    lc.cx = 100;
    ListView_InsertColumn(g_list, 0, &lc);
    SendMessageW(g_list, WM_SETFONT, (WPARAM)g_font, TRUE);

    g_btn_add = CreateWindowExW(0, L"BUTTON", L"＋ 添加",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_ADD, g_hi, NULL);
    SendMessageW(g_btn_add, WM_SETFONT, (WPARAM)g_font, TRUE);

    g_empty = CreateWindowExW(0, L"STATIC",
                              L"暂无待办，点击下方“＋ 添加”新建",
                              WS_CHILD | SS_CENTER | SS_CENTERIMAGE,
                              0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_EMPTY, g_hi, NULL);
    g_hint = CreateWindowExW(0, L"STATIC",
                             L"双击任务可添加详情和链接 · 关闭窗口即驻留托盘",
                             WS_CHILD | SS_RIGHT | SS_ENDELLIPSIS,
                             0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_HINT, g_hi, NULL);
    SendMessageW(g_empty, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(g_hint, WM_SETFONT, (WPARAM)g_font, TRUE);

    g_msg_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    tray_add(hwnd);
    reload_list();
    layout_main(hwnd);
}

static void on_dpichanged(HWND hwnd, WPARAM wp, LPARAM lp)
{
    g_dpi = (UINT)HIWORD(wp);
    make_fonts();
    SendMessageW(g_list, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(g_btn_add, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(g_empty, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(g_hint, WM_SETFONT, (WPARAM)g_font, TRUE);
    RECT *r = (RECT *)lp;
    SetWindowPos(hwnd, NULL, r->left, r->top,
                 r->right - r->left, r->bottom - r->top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    layout_main(hwnd);
}

static LRESULT on_notify(HWND hwnd, LPARAM lp)
{
    (void)hwnd;
    NMHDR *nm = (NMHDR *)lp;
    if (nm->idFrom != IDC_LIST) return 0;

    switch (nm->code) {
    case NM_DBLCLK: {
        NMITEMACTIVATE *ia = (NMITEMACTIVATE *)lp;
        /* 跳过复选框区域的快速双击（避免误触发详情） */
        if (ia->iItem >= 0 && ia->ptAction.x >= MulDiv(26, (int)g_dpi, 96))
            open_detail(ia->iItem);
        return 0;
    }
    case NM_RETURN: {
        int sel = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
        if (sel >= 0) open_detail(sel);
        return 0;
    }
    case NM_RCLICK: {
        DWORD mp = GetMessagePos();
        POINT pt = { GET_X_LPARAM(mp), GET_Y_LPARAM(mp) };
        show_list_menu(pt);
        return 0;
    }
    case LVN_KEYDOWN: {
        NMLVKEYDOWN *kd = (NMLVKEYDOWN *)lp;
        if (kd->wVKey == VK_DELETE) {
            int sel = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
            if (sel >= 0) ask_delete(sel);
        }
        return 0;
    }
    case LVN_ITEMCHANGED: {
        NMLISTVIEW *p = (NMLISTVIEW *)lp;
        if (g_loading || p->iItem < 0) return 0;
        if ((p->uChanged & LVIS_STATEIMAGEMASK) && p->uOldState != p->uNewState) {
            int checked = ((p->uNewState & LVIS_STATEIMAGEMASK) >> 12) == 2;
            if (g_store.items[p->iItem].done != checked) {
                g_store.items[p->iItem].done = checked;
                if (g_data_path[0]) store_save(&g_store, g_data_path, g_pos);
                InvalidateRect(g_list, NULL, FALSE);
            }
        }
        return 0;
    }
    case NM_CUSTOMDRAW: {
        NMLVCUSTOMDRAW *cd = (NMLVCUSTOMDRAW *)lp;
        switch (cd->nmcd.dwDrawStage) {
        case CDDS_PREPAINT:
            return CDRF_NOTIFYITEMDRAW;
        case CDDS_ITEMPREPAINT: {
            int i = (int)cd->nmcd.dwItemSpec;
            if (i >= 0 && i < g_store.n && g_store.items[i].done) {
                SelectObject(cd->nmcd.hdc, g_font_strike);
                SetTextColor(cd->nmcd.hdc, RGB(160, 160, 160));
                return CDRF_NEWFONT;
            }
            return CDRF_DODEFAULT;
        }
        }
        return CDRF_DODEFAULT;
    }
    }
    return 0;
}

static void on_tray(HWND hwnd, LPARAM lp)
{
    if (lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK) {
        show_main(hwnd);
    } else if (lp == WM_RBUTTONUP) {
        SetForegroundWindow(hwnd);
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, IDM_TRAY_SHOW, L"显示主窗口");
        AppendMenuW(m, MF_STRING, IDM_TRAY_EXIT, L"退出");
        POINT pt;
        GetCursorPos(&pt);
        int cmd = TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                   pt.x, pt.y, hwnd, NULL);
        DestroyMenu(m);
        if (cmd == IDM_TRAY_SHOW) show_main(hwnd);
        else if (cmd == IDM_TRAY_EXIT) DestroyWindow(hwnd);
        PostMessageW(hwnd, WM_NULL, 0, 0);
    }
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_CREATE:
        on_create(hwnd);
        return 0;

    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) layout_main(hwnd);
        return 0;

    case WM_GETMINMAXINFO: {
        MINMAXINFO *mmi = (MINMAXINFO *)lp;
        mmi->ptMinTrackSize.x = MulDiv(340, (int)g_dpi, 96);
        mmi->ptMinTrackSize.y = MulDiv(280, (int)g_dpi, 96);
        return 0;
    }

    case WM_CLOSE:
        /* 关闭 = 隐藏到托盘，继续后台运行 */
        save_all_pos();
        ShowWindow(hwnd, SW_HIDE);
        return 0;

    case WM_QUERYENDSESSION:
        return TRUE;

    case WM_ENDSESSION:
        if (wp) save_all_pos();
        return 0;

    case WM_DPICHANGED:
        on_dpichanged(hwnd, wp, lp);
        return 0;

    case WM_COMMAND:
        if (LOWORD(wp) == IDC_BTN_ADD) {
            on_add();
            return 0;
        }
        break;

    case WM_APP_TRAY:
        on_tray(hwnd, lp);
        return 0;

    case WM_APP_SHOW:
        show_main(hwnd);
        return 0;

    case WM_CTLCOLORSTATIC: {
        HWND ctl = (HWND)lp;
        if (ctl == g_hint || ctl == g_empty) {
            HDC dc = (HDC)wp;
            SetTextColor(dc, RGB(140, 140, 140));
            SetBkMode(dc, TRANSPARENT);
            return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        }
        break;
    }

    case WM_NOTIFY:
        return on_notify(hwnd, lp);

    case WM_DESTROY: {
        NOTIFYICONDATAW nid;
        memset(&nid, 0, sizeof(nid));
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd;
        nid.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        save_all_pos();
        store_free(&g_store);
        if (g_font) DeleteObject(g_font);
        if (g_font_strike) DeleteObject(g_font_strike);
        PostQuitMessage(0);
        return 0;
    }
    }

    if (g_msg_taskbar_created && m == g_msg_taskbar_created) {
        /* Explorer 重启后重建托盘图标 */
        if (!IsWindowVisible(hwnd)) tray_readd(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, m, wp, lp);
}

/* ---------- 数据文件路径：%APPDATA%\SimpleTodo\todo.md ---------- */
static int build_data_path(void)
{
    PWSTR app = NULL;
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_RoamingAppData, 0, NULL, &app)))
        return 0;
    wchar_t dir[512], full[1024], legacy[1024];
    swprintf(dir, 512, L"%ls\\SimpleTodo", app);
    CreateDirectoryW(dir, NULL);
    swprintf(full, 1024, L"%ls\\%ls", dir, DATA_FILE);
    swprintf(legacy, 1024, L"%ls\\%ls", dir, LEGACY_FILE);
    CoTaskMemFree(app);

    char *u = w2u(full);
    if (!u) return 0;
    strncpy(g_data_path, u, sizeof(g_data_path) - 1);
    g_data_path[sizeof(g_data_path) - 1] = '\0';
    free(u);

    u = w2u(legacy);
    if (!u) return 0;
    strncpy(g_legacy_path, u, sizeof(g_legacy_path) - 1);
    g_legacy_path[sizeof(g_legacy_path) - 1] = '\0';
    free(u);
    return 1;
}

/* 加载数据；todo.md 不存在时尝试读取旧版 todos.txt 并迁移成 Markdown */
static void load_store_with_migration(void)
{
    int r = store_load(&g_store, g_data_path, g_pos);
    if (r == -1 && g_legacy_path[0]) {
        if (store_load(&g_store, g_legacy_path, g_pos) == 0)
            store_save(&g_store, g_data_path, g_pos); /* 生成 todo.md（旧文件保留不删） */
    }
}

/* ---------- 入口 ---------- */
int APIENTRY wWinMain(HINSTANCE hi, HINSTANCE prev, PWSTR cmd, int show)
{
    (void)prev; (void)cmd; (void)show;
    g_hi = hi;

    /* 单实例：二次启动时唤起已有窗口 */
    HANDLE mutex = CreateMutexW(NULL, TRUE, L"Local\\SimpleTodo.Instance");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND ex = FindWindowW(APP_CLASS, NULL);
        if (ex) PostMessageW(ex, WM_APP_SHOW, 0, 0);
        return 0;
    }

    if (FAILED(OleInitialize(NULL))) return 1;
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES;
    InitCommonControlsEx(&icc);

    register_link_view();
    build_data_path();

    /* 先读数据（拿窗口位置），再创建窗口 */
    load_store_with_migration();

    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    int w = MulDiv(420, (int)g_dpi, 96), h = MulDiv(640, (int)g_dpi, 96);
    if (g_pos[2] > 0 && g_pos[3] > 0) {
        w = g_pos[2]; h = g_pos[3];
        if (g_pos[0] != -1) {
            RECT rr = { g_pos[0], g_pos[1], g_pos[0] + w, g_pos[1] + h };
            if (MonitorFromRect(&rr, MONITOR_DEFAULTTONULL)) {
                x = g_pos[0]; y = g_pos[1];
            }
        }
    }

    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.lpszClassName = APP_CLASS;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1));
    if (!wc.hIcon) wc.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&wc);

    HWND wnd = CreateWindowExW(0, APP_CLASS, APP_TITLE, WS_OVERLAPPEDWINDOW,
                               x, y, w, h, NULL, NULL, hi, NULL);
    if (!wnd) {
        OleUninitialize();
        return 1;
    }
    g_main = wnd;
    ShowWindow(wnd, SW_SHOW);
    UpdateWindow(wnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (mutex) ReleaseMutex(mutex);
    OleUninitialize();
    return (int)msg.wParam;
}
