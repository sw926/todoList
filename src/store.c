/* store.c — SimpleTodo 数据存储层（todo.md，Markdown 纯文本）
 *
 * 文件格式（UTF-8，Markdown，人类可读、可手改、可备份）：
 *   # 待办清单
 *   <!-- 窗口: x y w h -->          可选：窗口位置
 *   - [ ] 一句话描述                 未完成任务
 *   - [x] 一句话描述                 已完成任务
 *     > 详细描述行...                0..n 行（缩进引用，"> "后为原文）
 *     - `C:\path\文件.txt`           0..n 条资料链接（代码段包裹）
 *
 * 说明：
 *  - 描述中的换行写为多行 "  > "，空行写为 "  >"
 *  - 链接路径含反引号时用双反引号包裹："  - `` 路径 ``"
 *  - 未知行在加载时被忽略（向前兼容，手写笔记不影响）
 *  - 兼容读取旧版 todos.txt 行格式（含 "#T"/"t:"/"s:"/"l:"），保存一律为新格式
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "store.h"

#ifdef _WIN32
#include <windows.h>
#endif

/* ---------- 工具 ---------- */

static char *xstrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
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

/* ---------- 文件 I/O（Windows 上支持 UTF-8 路径） ---------- */

#ifdef _WIN32
static wchar_t *u8_to_wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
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
    memset(t, 0, sizeof(*t));
}

void store_free(Store *st)
{
    for (int i = 0; i < st->n; i++) todo_clear(&st->items[i]);
    free(st->items);
    memset(st, 0, sizeof(*st));
}

static int store_push(Store *st, const Todo *t)
{
    if (st->n >= st->cap) {
        int ncap = st->cap ? st->cap * 2 : 16;
        Todo *ni = (Todo *)realloc(st->items, (size_t)ncap * sizeof(Todo));
        if (!ni) return -1;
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
    int idx = store_push(st, &t);
    if (idx < 0) free(t.text);
    return idx;
}

void todo_remove(Store *st, int idx)
{
    if (idx < 0 || idx >= st->n) return;
    todo_clear(&st->items[idx]);
    memmove(&st->items[idx], &st->items[idx + 1],
            (size_t)(st->n - idx - 1) * sizeof(Todo));
    st->n--;
}

int link_add(Todo *t, const char *path)
{
    char **nl = (char **)realloc(t->links, (size_t)(t->nlinks + 1) * sizeof(char *));
    if (!nl) return -1;
    t->links = nl;
    char *p = xstrdup(path);
    if (!p) return -1;
    t->links[t->nlinks++] = p;
    return t->nlinks - 1;
}

/* ---------- 读取：整文件读入 + 逐行解析 ---------- */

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

/* 跳过行首 UTF-8 BOM */
static const char *skip_bom(const char *s)
{
    if ((unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB &&
        (unsigned char)s[2] == 0xBF)
        return s + 3;
    return s;
}

/* ---------- 旧版格式解析（兼容 todos.txt） ---------- */

static void parse_legacy(const char *data, Store *st, int pos_out[4])
{
    char *buf = xstrdup(skip_bom(data));
    if (!buf) return;

    Todo cur;
    memset(&cur, 0, sizeof(cur));
    int have = 0;

    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        size_t len = strlen(line);
        if (len && line[len - 1] == '\r') line[len - 1] = '\0';

        if (strcmp(line, "#T") == 0) {
            if (have) store_push(st, &cur);
            memset(&cur, 0, sizeof(cur));
            have = 1;
        } else if (pos_out && strncmp(line, "#W ", 3) == 0 && !have) {
            int x, y, w, h;
            if (sscanf(line + 3, "%d %d %d %d", &x, &y, &w, &h) == 4) {
                pos_out[0] = x; pos_out[1] = y; pos_out[2] = w; pos_out[3] = h;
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

        line = nl ? nl + 1 : NULL;
    }
    if (have) store_push(st, &cur);

    free(buf);
}

/* ---------- Markdown 格式解析 ---------- */

static void parse_md(const char *data, Store *st, int pos_out[4])
{
    char *buf = xstrdup(skip_bom(data));
    if (!buf) return;

    Todo cur;
    memset(&cur, 0, sizeof(cur));
    int have = 0;
    const size_t win_tag_len = strlen("<!-- 窗口:");

    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        size_t len = strlen(line);
        if (len && line[len - 1] == '\r') line[len - 1] = '\0';

        const char *p = line;
        while (*p == ' ' || *p == '\t') p++;

        /* 窗口位置（HTML 注释，不可见元数据） */
        if (pos_out && strncmp(p, "<!-- 窗口:", win_tag_len) == 0) {
            int x, y, w, h;
            if (sscanf(p + win_tag_len, " %d %d %d %d", &x, &y, &w, &h) == 4) {
                pos_out[0] = x; pos_out[1] = y; pos_out[2] = w; pos_out[3] = h;
            }
        }
        /* 任务行："- [ ] " / "- [x] "（允许行尾即结束） */
        else if (p[0] == '-' && p[1] == ' ' && p[2] == '[' &&
                 (p[3] == ' ' || p[3] == 'x' || p[3] == 'X') && p[4] == ']' &&
                 (p[5] == ' ' || p[5] == '\0')) {
            if (have) store_push(st, &cur);
            memset(&cur, 0, sizeof(cur));
            cur.done = (p[3] != ' ');
            cur.text = xstrdup(p[5] == ' ' ? p + 6 : p + 5);
            have = 1;
        }
        /* 描述行：缩进引用 "  > 原文" */
        else if (have && p[0] == '>') {
            const char *rest = p + 1;
            if (*rest == ' ') rest++;
            desc_append(&cur.desc, rest);
        }
        /* 链接行："- `路径`"（单反引号包裹）或 "- `` 路径 ``"（路径含反引号时双包裹） */
        else if (have && p[0] == '-' && p[1] == ' ') {
            const char *q = p + 2;
            const char *b1 = strchr(q, '`');
            if (b1) {
                int dbl = (b1[1] == '`');
                const char *start = b1 + (dbl ? 2 : 1);
                const char *b2 = strrchr(q, '`');
                const char *end = NULL;
                if (dbl) {
                    /* 双反引号：结尾必须是连续两个 ` */
                    if (b2 > b1 && b2[-1] == '`' && b2 - 1 > start) end = b2 - 1;
                } else {
                    if (b2 > start) end = b2;
                }
                if (end) {
                    size_t n = (size_t)(end - start);
                    char *tmp = (char *)malloc(n + 1);
                    if (tmp) {
                        memcpy(tmp, start, n);
                        tmp[n] = '\0';
                        if (n >= 2 && tmp[0] == ' ' && tmp[n - 1] == ' ') {
                            tmp[n - 1] = '\0';
                            memmove(tmp, tmp + 1, n - 1);
                        }
                        link_add(&cur, tmp);
                        free(tmp);
                    }
                }
            }
        }
        /* 空行：结束当前任务块 */
        else if (have && p[0] == '\0') {
            store_push(st, &cur);
            memset(&cur, 0, sizeof(cur));
            have = 0;
        }
        /* 其他行：忽略（手写笔记、标题等不影响） */

        line = nl ? nl + 1 : NULL;
    }
    if (have) store_push(st, &cur);

    free(buf);
}

/* ---------- Markdown 写出 ---------- */

static int write_link_md(FILE *f, const char *path)
{
    if (strchr(path, '`'))
        return fprintf(f, "  - `` %s ``\n", path) > 0;
    return fprintf(f, "  - `%s`\n", path) > 0;
}

static int write_md(FILE *f, const Store *st, const int pos_in[4])
{
    if (fprintf(f, "# 待办清单\n\n") <= 0) return -1;
    if (fprintf(f,
        "<!-- SimpleTodo 数据文件（Markdown）。约定：\"- [ ]\"/\"- [x]\" 为待办/完成；\n"
        "     \"  > \" 开头的行是详细描述；\"  - `路径`\" 是资料链接。 -->\n") <= 0) return -1;
    if (pos_in && pos_in[2] > 0 &&
        fprintf(f, "<!-- 窗口: %d %d %d %d -->\n",
                pos_in[0], pos_in[1], pos_in[2], pos_in[3]) <= 0) return -1;
    if (fputc('\n', f) == EOF) return -1;

    for (int i = 0; i < st->n; i++) {
        const Todo *t = &st->items[i];
        if (fprintf(f, "- [%c] %s\n", t->done ? 'x' : ' ',
                    t->text ? t->text : "") <= 0) return -1;

        /* 描述：多行 → "  > " 引用行；空行 → "  >"
         * 行尾 \r 属于内容（Windows CRLF 换行），补写一个 \r，
         * 使其不被读取时的"行尾 \r 剥离"吃掉。 */
        if (t->desc) {
            const char *d = t->desc;
            while (*d) {
                const char *nl = strchr(d, '\n');
                size_t len = nl ? (size_t)(nl - d) : strlen(d);
                if (len == 0) {
                    if (fputs("  >\n", f) == EOF) return -1;
                } else {
                    int extra_cr = (d[len - 1] == '\r');
                    if (fputs("  > ", f) == EOF) return -1;
                    if (fwrite(d, 1, len, f) != len) return -1;
                    if (extra_cr && fputc('\r', f) == EOF) return -1;
                    if (fputc('\n', f) == EOF) return -1;
                }
                d = nl ? nl + 1 : d + len;
            }
        }
        for (int j = 0; j < t->nlinks; j++)
            if (!write_link_md(f, t->links[j])) return -1;

        if (fputc('\n', f) == EOF) return -1;
    }
    return 0;
}

/* ---------- 对外接口 ---------- */

int store_load(Store *st, const char *path_utf8, int pos_out[4])
{
    memset(st, 0, sizeof(*st));
    if (pos_out) { pos_out[0] = pos_out[1] = pos_out[2] = pos_out[3] = -1; }

    FILE *f = open_file(path_utf8, "rb");
    if (!f) return -1; /* 文件不存在 → 空库（首次运行） */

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

    if (looks_like_legacy(data))
        parse_legacy(data, st, pos_out);
    else
        parse_md(data, st, pos_out);
    free(data);
    return 0;
}

int store_save(const Store *st, const char *path_utf8, const int pos_in[4])
{
    size_t plen = strlen(path_utf8);
    char *tmp = (char *)malloc(plen + 8);
    char *bak = (char *)malloc(plen + 8);
    if (!tmp || !bak) { free(tmp); free(bak); return -1; }
    snprintf(tmp, plen + 8, "%s.tmp", path_utf8);
    snprintf(bak, plen + 8, "%s.bak", path_utf8);

    FILE *f = open_file(tmp, "wb");
    if (!f) { free(tmp); free(bak); return -1; }

    int fail = write_md(f, st, pos_in);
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
