/* store.c — SimpleTodo 数据存储层（todo.md，Markdown 纯文本）
 *
 * 文件格式（UTF-8，Markdown，人类可读、可手改、可备份）：
 *   # 待办清单
 *   <!-- SimpleTodo 数据文件 … -->      格式说明
 *   <!-- 窗口: x y w h max dpi -->      可选：窗口位置（max=1 表示最大化，dpi=记录时的缩放）
 *
 *   ## 用户自己的标题、备注            不属于任务块的行：原样保留
 *   - [ ] 一句话描述                   未完成任务
 *   - [x] 一句话描述                   已完成任务
 *     > 详细描述行...                  紧跟任务行的 "  > " 行
 *     - `C:\path\文件.txt`             紧跟任务行的 "  - `路径`" 行
 *
 * 规则：
 *  - 任务块 = 任务行 + 紧随其后的描述行 / 链接行，遇到其他任何行即结束；
 *    任务行之前的非任务行挂在它前面（Todo.pre），全部任务之后的放在 Store.tail
 *  - 描述换行一律写 LF；读取时行尾的 CR 被忽略
 *  - 链接路径含反引号或首尾空格时用双反引号包裹："  - `` 路径 ``"
 *  - 兼容读取旧版 todos.txt 行格式（"#T"/"d:"/"t:"/"s:"/"l:"），保存一律为新格式
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "store.h"

#ifdef _WIN32
#include <windows.h>
#endif

#define WIN_TAG     "<!-- 窗口:"          /* 窗口位置行的开头 */
#define HDR_COMMENT "<!-- SimpleTodo "    /* 格式说明注释的开头 */

/* ---------- 字符串 / 字符串数组 ---------- */

static char *xstrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

/* 追加到字符串数组末尾，接管 line 的所有权；失败时释放 line 并返回 -1 */
static int strv_push(char ***v, int *n, char *line)
{
    char **nv = (char **)realloc(*v, (size_t)(*n + 1) * sizeof(char *));
    if (!nv) { free(line); return -1; }
    *v = nv;
    (*v)[(*n)++] = line;
    return 0;
}

/* 把 src 的 n 个元素插到数组最前面，接管指针；成功返回 0，失败时所有权不变 */
static int strv_prepend(char ***dst, int *ndst, char **src, int nsrc)
{
    char **nv = (char **)malloc((size_t)(*ndst + nsrc) * sizeof(char *));
    if (!nv) return -1;
    memcpy(nv, src, (size_t)nsrc * sizeof(char *));
    memcpy(nv + nsrc, *dst, (size_t)*ndst * sizeof(char *));
    free(*dst);
    *dst = nv;
    *ndst += nsrc;
    return 0;
}

/* 把一行追加到多行字符串（\n 分隔） */
static void desc_append(char **pd, const char *line)
{
    if (!*pd) {
        *pd = xstrdup(line);
        return;
    }
    size_t a = strlen(*pd), b = strlen(line);
    char *nd = (char *)realloc(*pd, a + b + 2);
    if (!nd) return;
    *pd = nd;
    (*pd)[a] = '\n';
    memcpy(*pd + a + 1, line, b + 1);
}

/* 就地反转义（仅旧版格式使用）：\\n -> \n, \\r -> \r, \\\\ -> \\ */
static void unescape_inplace(char *s)
{
    size_t j = 0;
    for (size_t i = 0; s[i]; i++) {
        if (s[i] == '\\' && s[i + 1]) {
            char c = s[i + 1];
            if (c == 'n') s[j++] = '\n';
            else if (c == 'r') s[j++] = '\r';
            else s[j++] = c;
            i++;
        } else {
            s[j++] = s[i];
        }
    }
    s[j] = '\0';
}

static int is_blank(const char *s)
{
    for (; *s; s++)
        if (*s != ' ' && *s != '\t') return 0;
    return 1;
}

/* ---------- 文件 I/O（Windows 上支持 UTF-8 路径） ---------- */

#ifdef _WIN32
static wchar_t *u8_to_wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
#endif

static FILE *open_file(const char *path, const char *mode)
{
#ifdef _WIN32
    wchar_t *wpath = u8_to_wide(path);
    if (!wpath) return NULL;
    wchar_t wmode[8] = { 0 };
    for (int i = 0; mode[i] && i < 7; i++) wmode[i] = (wchar_t)mode[i];
    FILE *f = _wfopen(wpath, wmode);
    free(wpath);
    return f;
#else
    return fopen(path, mode);
#endif
}

#ifdef _WIN32
static int rename_path(const char *from, const char *to)
{
    wchar_t *wf = u8_to_wide(from), *wt = u8_to_wide(to);
    if (!wf || !wt) { free(wf); free(wt); return -1; }
    int r = MoveFileExW(wf, wt, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
    free(wf); free(wt);
    return r;
}
static int remove_path(const char *p)
{
    wchar_t *wp = u8_to_wide(p);
    if (!wp) return -1;
    int r = DeleteFileW(wp) ? 0 : -1;
    free(wp);
    return r;
}
#else
#define rename_path rename
#define remove_path remove
#endif

/* ---------- 结构操作 ---------- */

static void todo_clear(Todo *t)
{
    free(t->text);
    free(t->desc);
    for (int i = 0; i < t->nlinks; i++) free(t->links[i]);
    free(t->links);
    for (int i = 0; i < t->npre; i++) free(t->pre[i]);
    free(t->pre);
    memset(t, 0, sizeof(*t));
}

void store_free(Store *st)
{
    free(st->title);
    for (int i = 0; i < st->n; i++) todo_clear(&st->items[i]);
    free(st->items);
    for (int i = 0; i < st->ntail; i++) free(st->tail[i]);
    free(st->tail);
    memset(st, 0, sizeof(*st));
}

/* 追加一条（按值接管 t 的内存）；成功返回索引，失败返回 -1（此时 t 已被清理） */
static int store_push(Store *st, Todo *t)
{
    if (st->n >= st->cap) {
        int ncap = st->cap ? st->cap * 2 : 16;
        Todo *ni = (Todo *)realloc(st->items, (size_t)ncap * sizeof(Todo));
        if (!ni) { todo_clear(t); return -1; }
        st->items = ni;
        st->cap = ncap;
    }
    st->items[st->n++] = *t;
    return st->n - 1;
}

int todo_add(Store *st, const char *text)
{
    Todo t;
    memset(&t, 0, sizeof(t));
    t.text = xstrdup(text ? text : "");
    if (!t.text) return -1;
    return store_push(st, &t);
}

void todo_remove(Store *st, int idx)
{
    if (idx < 0 || idx >= st->n) return;
    Todo *t = &st->items[idx];

    /* 前面的用户内容不属于这条任务：转交给下一条任务（没有则转到文件末尾），
     * 避免删一条任务时把它上面的标题、备注一起带走 */
    if (t->npre > 0) {
        if (idx + 1 < st->n) {
            if (strv_prepend(&st->items[idx + 1].pre, &st->items[idx + 1].npre,
                             t->pre, t->npre) == 0) { free(t->pre); t->pre = NULL; t->npre = 0; }
        } else {
            if (strv_prepend(&st->tail, &st->ntail, t->pre, t->npre) == 0) {
                free(t->pre); t->pre = NULL; t->npre = 0;
            }
        }
    }

    todo_clear(t);
    memmove(&st->items[idx], &st->items[idx + 1],
            (size_t)(st->n - idx - 1) * sizeof(Todo));
    st->n--;
}

int link_add(Todo *t, const char *path)
{
    char *p = xstrdup(path ? path : "");
    if (!p) return -1;
    if (strv_push(&t->links, &t->nlinks, p) != 0) return -1;
    return t->nlinks - 1;
}

/* ---------- 逐行解析的公共小工具 ---------- */

/* 返回下一行（已去掉行尾 \r\n、以 \0 结尾，可就地修改），没有下一行时返回 NULL */
static char *next_line(char **cursor)
{
    char *s = *cursor;
    if (!s || !*s) { *cursor = NULL; return NULL; }
    char *nl = strchr(s, '\n');
    *cursor = nl ? nl + 1 : NULL;
    if (nl) *nl = '\0';
    size_t len = strlen(s);
    if (len && s[len - 1] == '\r') s[len - 1] = '\0';
    return s;
}

/* 跳过行首缩进；空格记 1，制表符记 4（超过 3 视为代码块，不算任务） */
static const char *skip_indent(const char *p, int *indent)
{
    int n = 0;
    for (; *p == ' ' || *p == '\t'; p++) n += (*p == ' ') ? 1 : 4;
    *indent = n;
    return p;
}

/* 跳过行首 UTF-8 BOM */
static const char *skip_bom(const char *s)
{
    if ((unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB &&
        (unsigned char)s[2] == 0xBF)
        return s + 3;
    return s;
}

/* 窗口位置行："<!-- 窗口: x y w h [max] [dpi] -->"，至少 4 个数 */
static void parse_window(const char *s, int pos[POS_N])
{
    int v[POS_N] = { 0, 0, 0, 0, 0, -1 };
    if (sscanf(s, " %d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) >= 4 &&
        v[2] > 0 && v[3] > 0)
        memcpy(pos, v, sizeof(v));
}

/* ---------- 旧版格式解析（兼容 todos.txt） ---------- */

/* 旧版 todos.txt 格式检测：存在恰为 "#T" 的行 */
static int looks_like_legacy(const char *data)
{
    const char *p = data;
    while (p && *p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len == 2 && strncmp(p, "#T", 2) == 0) return 1;
        p = nl ? nl + 1 : NULL;
    }
    return 0;
}

static void parse_legacy(char *buf, Store *st, int pos_out[POS_N])
{
    Todo cur;
    memset(&cur, 0, sizeof(cur));
    int have = 0;
    char *cursor = buf, *line;

    while ((line = next_line(&cursor)) != NULL) {
        if (strcmp(line, "#T") == 0) {
            if (have) store_push(st, &cur);
            memset(&cur, 0, sizeof(cur));
            have = 1;
        } else if (pos_out && strncmp(line, "#W ", 3) == 0 && !have) {
            int x, y, w, h;
            if (sscanf(line + 3, "%d %d %d %d", &x, &y, &w, &h) == 4 && w > 0 && h > 0) {
                pos_out[0] = x; pos_out[1] = y; pos_out[2] = w; pos_out[3] = h;
                pos_out[4] = 0; pos_out[5] = -1;
            }
        } else if (strncmp(line, "d:", 2) == 0) {
            cur.done = (line[2] == '1');
        } else if (strncmp(line, "t:", 2) == 0) {
            free(cur.text);
            unescape_inplace(line + 2);
            cur.text = xstrdup(line + 2);
        } else if (strncmp(line, "s:", 2) == 0) {
            unescape_inplace(line + 2);
            desc_append(&cur.desc, line + 2);
        } else if (strncmp(line, "l:", 2) == 0) {
            unescape_inplace(line + 2);
            link_add(&cur, line + 2);
        }
        /* 其他行：忽略 */
    }
    if (have) store_push(st, &cur);
}

/* ---------- Markdown 格式解析 ---------- */

/* 任务行："- [ ] 文本" / "- [x] 文本"（也接受 * 与大写 X） */
static int parse_task_line(const char *p, const char **text, int *done)
{
    if ((*p != '-' && *p != '*') || p[1] != ' ' || p[2] != '[' || p[4] != ']')
        return 0;
    if (p[3] != ' ' && p[3] != 'x' && p[3] != 'X') return 0;
    if (p[5] != ' ' && p[5] != '\0') return 0;
    *done = (p[3] != ' ');
    *text = (p[5] == ' ') ? p + 6 : p + 5;
    return 1;
}

/* 解析 "`路径`" / "`` 路径 ``" 里的代码段（q 指向第一个反引号之前）。
 * 双反引号形式用于路径含反引号或首尾空格的情况，按 CommonMark 规定两端各垫一个空格。
 * 定界符之后必须只有空白。成功返回 malloc 的路径，否则 NULL。 */
static char *parse_code_span(const char *q)
{
    int ticks = 0;
    while (*q == ' ' || *q == '\t') q++;
    while (q[ticks] == '`') ticks++;
    if (ticks != 1 && ticks != 2) return NULL;

    const char *start = q + ticks;
    const char *end = (ticks == 1) ? strchr(start, '`') : strstr(start, "``");
    if (!end) return NULL;
    for (const char *r = end + ticks; *r; r++)
        if (*r != ' ' && *r != '\t') return NULL;

    size_t n = (size_t)(end - start);
    if (n >= 2 && start[0] == ' ' && start[n - 1] == ' ') { start++; n -= 2; }
    char *out = (char *)malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, start, n);
    out[n] = '\0';
    return out;
}

/* 取走攒下的行，去掉首尾空行（保存时每块之间固定只写一个空行），作为一段"用户内容" */
static void take_pending(char ***pending, int *np, char ***out, int *nout)
{
    char **v = *pending;
    int a = 0, b = *np;
    while (a < b && is_blank(v[a])) { free(v[a]); a++; }
    while (b > a && is_blank(v[b - 1])) { free(v[b - 1]); b--; }
    if (a == b) { free(v); v = NULL; }
    else if (a > 0) memmove(v, v + a, (size_t)(b - a) * sizeof(char *));
    *out = v;
    *nout = b - a;
    *pending = NULL;
    *np = 0;
}

static void parse_md(char *buf, Store *st, int pos_out[POS_N])
{
    Todo cur;
    memset(&cur, 0, sizeof(cur));
    int have = 0, cur_indent = 0;
    char **pending = NULL;
    int npending = 0;
    int in_header = 1;   /* 还在文件头（标题、格式说明、窗口位置） */
    int seen_title = 0;
    int in_comment = 0;  /* 正在跳过多行的格式说明注释 */
    const size_t tag_len = strlen(WIN_TAG);
    const size_t hdr_len = strlen(HDR_COMMENT);
    char *cursor = buf, *line;

    while ((line = next_line(&cursor)) != NULL) {
        if (in_comment) {
            if (strstr(line, "-->")) in_comment = 0;
            continue;
        }

        int indent;
        const char *p = skip_indent(line, &indent);

        /* 文件头：由程序生成，读取时跳过。遇到第一行别的内容就离开头部 */
        if (in_header) {
            if (p[0] == '\0') continue;
            if (pos_out && strncmp(p, WIN_TAG, tag_len) == 0) { parse_window(p + tag_len, pos_out); continue; }
            /* 一级标题是文件标题：保留用户改过的标题，保存时原样写回 */
            if (!seen_title && p[0] == '#' && p[1] == ' ') {
                seen_title = 1;
                st->title = xstrdup(p);
                continue;
            }
            if (strncmp(p, HDR_COMMENT, hdr_len) == 0) {
                if (!strstr(line, "-->")) in_comment = 1;
                continue;
            }
            in_header = 0;
        }

        const char *text;
        int done;
        if (indent <= 3 && parse_task_line(p, &text, &done)) {
            if (have) store_push(st, &cur);
            memset(&cur, 0, sizeof(cur));
            take_pending(&pending, &npending, &cur.pre, &cur.npre);
            cur.text = xstrdup(text);
            cur.done = done;
            have = 1;
            cur_indent = indent;
            continue;
        }

        /* 任务块的延续：描述行、链接行（必须紧跟着任务块） */
        if (have && indent > cur_indent) {
            if (p[0] == '>') {
                const char *rest = p + 1;
                if (*rest == ' ') rest++;
                desc_append(&cur.desc, rest);
                continue;
            }
            if (p[0] == '-' && p[1] == ' ') {
                char *path = parse_code_span(p + 2);
                if (path) { strv_push(&cur.links, &cur.nlinks, path); continue; }
            }
        }

        /* 不属于任务块：结束当前块，这一行留给下一条任务（或文件末尾） */
        if (have) { store_push(st, &cur); memset(&cur, 0, sizeof(cur)); have = 0; }
        strv_push(&pending, &npending, xstrdup(line));
    }
    if (have) store_push(st, &cur);
    take_pending(&pending, &npending, &st->tail, &st->ntail);
}

/* ---------- Markdown 写出 ---------- */

static int write_link_md(FILE *f, const char *path)
{
    size_t n = strlen(path);
    int simple = !strchr(path, '`') && n > 0 && path[0] != ' ' && path[n - 1] != ' ';
    if (simple) return fprintf(f, "  - `%s`\n", path) > 0;
    return fprintf(f, "  - `` %s ``\n", path) > 0;
}

static int write_md(FILE *f, const Store *st, const int pos_in[POS_N])
{
    if (fprintf(f, "%s\n\n", st->title ? st->title : "# 待办清单") <= 0)
        return -1;
    if (fputs(
            "<!-- SimpleTodo 数据文件（Markdown）。写法：\"- [ ]\" / \"- [x]\" 是任务，\n"
            "     紧跟其后的 \"  > \" 行是详细描述，\"  - `路径`\" 行是资料链接；\n"
            "     其他内容（标题、备注等）不属于任务，会原样保留。 -->\n",
            f) == EOF)
        return -1;
    if (pos_in && pos_in[2] > 0 && pos_in[3] > 0 &&
        fprintf(f, "<!-- 窗口: %d %d %d %d %d %d -->\n", pos_in[0], pos_in[1], pos_in[2],
                pos_in[3], pos_in[4], pos_in[5]) <= 0)
        return -1;
    if (fputc('\n', f) == EOF) return -1;

    for (int i = 0; i < st->n; i++) {
        const Todo *t = &st->items[i];

        for (int j = 0; j < t->npre; j++)
            if (fprintf(f, "%s\n", t->pre[j]) <= 0) return -1;

        if (fprintf(f, "- [%c] %s\n", t->done ? 'x' : ' ',
                    t->text ? t->text : "") <= 0) return -1;

        /* 描述：多行 → "  > " 引用行；空行 → "  >"。
         * 换行统一写成 LF：行尾紧跟 \n 的 \r 是 Windows 换行的残留，不写入。 */
        if (t->desc) {
            const char *d = t->desc;
            while (*d) {
                const char *nl = strchr(d, '\n');
                size_t len = nl ? (size_t)(nl - d) : strlen(d);
                if (nl && len && d[len - 1] == '\r') len--;
                if (len == 0) {
                    if (fputs("  >\n", f) == EOF) return -1;
                } else {
                    if (fputs("  > ", f) == EOF) return -1;
                    if (fwrite(d, 1, len, f) != len) return -1;
                    if (fputc('\n', f) == EOF) return -1;
                }
                d = nl ? nl + 1 : d + strlen(d);
            }
        }
        for (int j = 0; j < t->nlinks; j++)
            if (!write_link_md(f, t->links[j])) return -1;

        if (fputc('\n', f) == EOF) return -1;
    }

    for (int j = 0; j < st->ntail; j++)
        if (fprintf(f, "%s\n", st->tail[j]) <= 0) return -1;
    return 0;
}

/* ---------- 对外接口 ---------- */

int store_load(Store *st, const char *path_utf8, int pos_out[POS_N])
{
    memset(st, 0, sizeof(*st));
    if (pos_out)
        for (int i = 0; i < POS_N; i++) pos_out[i] = -1;

    FILE *f = open_file(path_utf8, "rb");
    if (!f) return -1; /* 文件不存在 → 空库（首次运行） */

    /* 读入全部内容 */
    size_t cap = 8192, len = 0;
    char *data = (char *)malloc(cap);
    if (!data) { fclose(f); return -2; }
    for (;;) {
        if (len + 4096 > cap) {
            cap *= 2;
            char *nd = (char *)realloc(data, cap);
            if (!nd) { free(data); fclose(f); return -2; }
            data = nd;
        }
        size_t r = fread(data + len, 1, cap - len - 1, f);
        if (r == 0) break;
        len += r;
    }
    data[len] = '\0';
    int err = ferror(f);
    fclose(f);
    if (err) { free(data); return -2; }

    char *start = data + (skip_bom(data) - data); /* 跳过 UTF-8 BOM */
    if (looks_like_legacy(start))
        parse_legacy(start, st, pos_out);
    else
        parse_md(start, st, pos_out);
    free(data);
    return 0;
}

int store_save(const Store *st, const char *path_utf8, const int pos_in[POS_N])
{
    size_t plen = strlen(path_utf8);
    char *tmp = (char *)malloc(plen + 8);
    char *bak = (char *)malloc(plen + 8);
    if (!tmp || !bak) { free(tmp); free(bak); return -1; }
    snprintf(tmp, plen + 8, "%s.tmp", path_utf8);
    snprintf(bak, plen + 8, "%s.bak", path_utf8);

    FILE *f = open_file(tmp, "wb");
    if (!f) { free(tmp); free(bak); return -1; }

    int fail = write_md(f, st, pos_in) != 0;
    if (fflush(f) != 0) fail = 1;
    fclose(f);

    if (fail) {
        remove_path(tmp);
        free(tmp); free(bak);
        return -1;
    }

    /* 原子替换：path -> bak，tmp -> path */
    remove_path(bak);
    int have_old = rename_path(path_utf8, bak) == 0;
    if (rename_path(tmp, path_utf8) != 0) {
        if (have_old) rename_path(bak, path_utf8);
        remove_path(tmp);
        free(tmp); free(bak);
        return -1;
    }
    remove_path(bak);
    free(tmp); free(bak);
    return 0;
}
