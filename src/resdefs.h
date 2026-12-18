/* resdefs.h — 资源脚本用到的窗口 / 对话框 / 控件样式常量
 *
 * MinGW 的 windres 不会自动提供这些常量（它们在 windows.h 里，而 windows.h 不能直接
 * 包含进 .rc），所以在这里按 winuser.h 的取值补上。已定义过时不重复定义，
 * 这样在包含了 winresrc.h 的环境里也能共用。
 * 只给 res.rc 使用；main.c 走 windows.h。
 */
#ifndef RESDEFS_H
#define RESDEFS_H

#ifndef WS_POPUP
#define WS_POPUP        0x80000000L
#endif
#ifndef WS_CAPTION
#define WS_CAPTION      0x00C00000L
#endif
#ifndef WS_SYSMENU
#define WS_SYSMENU      0x00080000L
#endif
#ifndef WS_TABSTOP
#define WS_TABSTOP      0x00010000L
#endif
#ifndef WS_VSCROLL
#define WS_VSCROLL      0x00200000L
#endif
#ifndef WS_BORDER
#define WS_BORDER       0x00800000L
#endif
#ifndef DS_MODALFRAME
#define DS_MODALFRAME   0x00000080L
#endif
#ifndef DS_SHELLFONT
#define DS_SHELLFONT    0x00000048L   /* DS_SETFONT | DS_FIXEDSYS：使用系统消息字体 */
#endif
#ifndef DS_CENTER
#define DS_CENTER       0x00000800L
#endif
#ifndef ES_AUTOHSCROLL
#define ES_AUTOHSCROLL  0x00000080L
#endif
#ifndef ES_MULTILINE
#define ES_MULTILINE    0x00000004L
#endif
#ifndef ES_AUTOVSCROLL
#define ES_AUTOVSCROLL  0x00000040L
#endif
#ifndef ES_WANTRETURN
#define ES_WANTRETURN   0x00001000L   /* 多行编辑框里回车换行，而不是触发默认按钮 */
#endif
#ifndef SS_ENDELLIPSIS
#define SS_ENDELLIPSIS  0x00004000L
#endif
#ifndef IDOK
#define IDOK            1
#endif
#ifndef IDCANCEL
#define IDCANCEL        2
#endif

#endif
