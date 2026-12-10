/* store.c — SimpleTodo 数据存储层
 *
 * 文件格式（UTF-8 纯文本，行分隔，人类可读）：
 *   #W x y w h        窗口位置（可选，最多一条）
 *   #T                 开始一条待办
 *   d:0|1              是否完成
 *   t:<text>           一句话描述
 *   s:<desc>           详细描述（可多条，按顺序拼接？不——整段转义存一条）
 *   l:<link>           资料链接（0..n 条）
 *
 * 所有字段值经过转义：'\\'->"\\\\", '\n'->"\\n", '\r'->"\\r"，
 * 因此字段内容本身不会破坏行结构。未知行在加载时被忽略（向前兼容）。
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

/* 计算转义后需要的长度并写入；返回写入的字符数（不含结尾 0） */
static size_t escape_write(const char *src, char *dst)
{
    size_t j = 0;
    for (const char *p = src; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\\') { dst[j++] = '\\'; dst[j++] = '\\'; }
        else if (c == '\n') { dst[j++] = '\\'; dst[j++] = 'n'; }
        else if (c == '\r') { dst[j++] = '\\'; dst[j++] = 'r'; }
        else dst[j++] = (char)c;
    }
    dst[j] = '\0';
    return j;
}

static char *escape_dup(const char *src)
{
    size_t n = strlen(src);
    char *dst = (char *)malloc(n * 2 + 1);
    if (!dst) return NULL;
    escape_write(src, dst);
    return dst;
}

/* 就地反转义 */
static void unescape_inplace(char *s)
{
    size_t j = 0;
    for (size_t i = 0; s[i]; i++) {
        if (s[i] == '\\' && s[i + 1]) {
            char c = s[i + 1];
            if (c == 'n') s[j++] = '\n';
            else if (c == 'r') s[j++] = '\r';
            else s[j++] = c; /* \\ 或未知转义 */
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
    wchar_t wmode[8] = {0};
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

/* ---------- 加载 ---------- */

/* 逐行读取已读入内存的缓冲区（\0 结尾），对每行回调风格的解析 */
static void parse_lines(const char *data, Store *st, int pos_out[4])
{
    if (pos_out) { pos_out[0] = pos_out[1] = pos_out[2] = pos_out[3] = -1; }

    char *buf = xstrdup(data);
    if (!buf) return;

    Todo cur;
    memset(&cur, 0, sizeof(cur));
    int have = 0;

    char *line = buf;
    /* 跳过 UTF-8 BOM */
    if ((unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB &&
        (unsigned char)line[2] == 0xBF)
        line += 3;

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
            if (cur.desc) {
                /* 极少见：多条 s: 行，拼接（保留两段内容） */
                size_t a = strlen(cur.desc), b = strlen(line + 2);
                char *nd = (char *)malloc(a + b + 2);
                if (nd) {
                    memcpy(nd, cur.desc, a);
                    nd[a] = '\n';
                    memcpy(nd + a + 1, line + 2, b + 1);
                    free(cur.desc);
                    cur.desc = nd;
                }
            } else {
                cur.desc = xstrdup(line + 2);
            }
        } else if (strncmp(line, "l:", 2) == 0) {
            unescape_inplace(line + 2);
            link_add(&cur, line + 2);
        }
        /* 其他行：忽略（向前兼容） */

        line = nl ? nl + 1 : NULL;
    }
    if (have) store_push(st, &cur);

    free(buf);
}

int store_load(Store *st, const char *path_utf8, int pos_out[4])
{
    memset(st, 0, sizeof(*st));
    if (pos_out) { pos_out[0] = pos_out[1] = pos_out[2] = pos_out[3] = -1; }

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

    parse_lines(data, st, pos_out);
    free(data);
    return 0;
}

/* ---------- 保存 ---------- */

static int save_field(FILE *f, const char *tag, const char *value)
{
    char *esc = escape_dup(value ? value : "");
    if (!esc) return -1;
    int ok = fprintf(f, "%s%s\n", tag, esc) > 0;
    free(esc);
    return ok ? 0 : -1;
}

int store_save(const Store *st, const char *path_utf8, const int pos_in[4])
{
    size_t plen = strlen(path_utf8);
    char *tmp  = (char *)malloc(plen + 8);
    char *bak  = (char *)malloc(plen + 8);
    if (!tmp || !bak) { free(tmp); free(bak); return -1; }
    snprintf(tmp, plen + 8, "%s.tmp", path_utf8);
    snprintf(bak, plen + 8, "%s.bak", path_utf8);

    FILE *f = open_file(tmp, "wb");
    if (!f) { free(tmp); free(bak); return -1; }

    int fail = 0;
    if (pos_in && pos_in[2] > 0)
        fail |= fprintf(f, "#W %d %d %d %d\n",
                        pos_in[0], pos_in[1], pos_in[2], pos_in[3]) <= 0;

    for (int i = 0; i < st->n && !fail; i++) {
        const Todo *t = &st->items[i];
        fail |= fprintf(f, "#T\nd:%d\n", t->done ? 1 : 0) <= 0;
        if (!fail) fail |= save_field(f, "t:", t->text);
        if (!fail && t->desc) fail |= save_field(f, "s:", t->desc);
        for (int j = 0; j < t->nlinks && !fail; j++)
            fail |= save_field(f, "l:", t->links[j]);
    }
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
