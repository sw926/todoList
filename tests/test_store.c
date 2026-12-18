/* test_store.c — 数据存储层单元测试（Markdown 格式 + 旧版兼容 + 用户内容保留） */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/store.h"

static int fails = 0;

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); fails++; } \
} while (0)

static int strv_equal(char **a, int na, const char *const *b, int nb)
{
    if (na != nb) return 0;
    for (int i = 0; i < na; i++)
        if (strcmp(a[i], b[i]) != 0) return 0;
    return 1;
}

static int todo_equal(const Todo *a, const Todo *b)
{
    if (a->done != b->done) return 0;
    if (!a->text || !b->text || strcmp(a->text, b->text) != 0) return 0;
    if ((a->desc == NULL) != (b->desc == NULL)) return 0;
    if (a->desc && strcmp(a->desc, b->desc) != 0) return 0;
    if (a->nlinks != b->nlinks) return 0;
    for (int i = 0; i < a->nlinks; i++)
        if (strcmp(a->links[i], b->links[i]) != 0) return 0;
    return 1;
}

/* strdup 是 POSIX 函数，C11 严格模式下不可见；自带一个可移植版本 */
static char *dup_str(const char *s)
{
    char *p = malloc(strlen(s) + 1);
    if (p) strcpy(p, s);
    return p;
}

/* desc 必须是堆内存（store_free 会 free 它） */
static void set_desc(Todo *t, const char *d)
{
    t->desc = dup_str(d);
}

static void write_bytes(const char *path, const char *data)
{
    FILE *f = fopen(path, "wb");
    if (!f) { printf("FAIL cannot write %s\n", path); fails++; return; }
    fwrite(data, 1, strlen(data), f);
    fclose(f);
}

static char *read_file(const char *path)
{
    static char buf[65536];
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    return buf;
}

static void check_items_equal(const Store *a, const Store *b)
{
    CHECK(b->n == a->n);
    for (int i = 0; i < a->n && i < b->n; i++) {
        if (!todo_equal(&a->items[i], &b->items[i]))
            printf("FAIL item %d differs: [%s] vs [%s]\n", i, a->items[i].text, b->items[i].text);
        CHECK(todo_equal(&a->items[i], &b->items[i]));
    }
}

static void check_pos(const int *pos, int x, int y, int w, int h, int max, int dpi)
{
    CHECK(pos[0] == x && pos[1] == y && pos[2] == w && pos[3] == h);
    CHECK(pos[4] == max && pos[5] == dpi);
}

/* ---------- Markdown 往返 ---------- */

static void test_roundtrip(const char *path)
{
    Store s;
    memset(&s, 0, sizeof(s));

    static const char desc_lf[] = "第一行\n第二行\n带反斜杠 \\ 引号 \" 中文 🎉\n\n新段落";
    int i1 = todo_add(&s, "买牛奶");
    s.items[i1].done = 1;

    int i2 = todo_add(&s, "Fix bug C:\\Users\\sun\\file.txt");
    /* 其中的 \r\n 是 Windows 文本框给出的换行：保存后应规范化为 \n */
    set_desc(&s.items[i2], "第一行\r\n第二行\r\n带反斜杠 \\ 引号 \" 中文 🎉\n\n新段落\r\n");
    link_add(&s.items[i2], "C:\\Program Files (x86)\\Some App");
    link_add(&s.items[i2], "D:/x y/z 文件夹/");
    link_add(&s.items[i2], "/Users/sunwei/Develop");

    todo_add(&s, "空详情任务");

    int pos[POS_N] = { 100, 200, 420, 640, 1, 144 };
    CHECK(store_save(&s, path, pos) == 0);

    /* 检查写出的是 Markdown 结构 */
    const char *txt = read_file(path);
    CHECK(txt && strstr(txt, "# 待办清单"));
    CHECK(txt && strstr(txt, "- [x] 买牛奶"));
    CHECK(txt && strstr(txt, "- [ ] 空详情任务"));
    CHECK(txt && strstr(txt, "  > 第一行\n  > 第二行\n"));
    CHECK(txt && strstr(txt, "  >\n"));                 /* 空描述行 */
    CHECK(txt && strstr(txt, "  > 新段落\n"));
    CHECK(txt && strstr(txt, "  - `C:\\Program Files (x86)\\Some App`"));
    CHECK(txt && strstr(txt, "<!-- 窗口: 100 200 420 640 1 144 -->"));
    CHECK(txt && strchr(txt, '\r') == NULL);            /* 文件里不出现 CR */
    CHECK(txt && txt[0] == '#' && txt[strlen(txt) - 1] == '\n');   /* 以标题开头、换行结尾 */

    Store s2;
    memset(&s2, 0, sizeof(s2));
    int pos2[POS_N];
    CHECK(store_load(&s2, path, pos2) == 0);
    CHECK(s2.ntail == 0 && s2.items[0].npre == 0);
    check_pos(pos2, 100, 200, 420, 640, 1, 144);

    /* 读回来的描述应为规范化后的 LF 换行 */
    CHECK(s2.items[i2].desc && strcmp(s2.items[i2].desc, desc_lf) == 0);
    set_desc(&s.items[i2], desc_lf);                   /* 以规范化后的内容为准比较 */
    check_items_equal(&s, &s2);

    store_free(&s);
    store_free(&s2);
}

/* 路径含反引号 / 首尾空格 → 双反引号包裹往返 */
static void test_odd_links(const char *path)
{
    static const char *const links[] = {
        "C:\\a`b.txt", "C:\\普通.txt", "C:\\weird`name", " leading space", "trailing space ",
    };
    Store s;
    memset(&s, 0, sizeof(s));
    int i = todo_add(&s, "奇怪的链接");
    for (size_t j = 0; j < sizeof(links) / sizeof(links[0]); j++)
        CHECK(link_add(&s.items[i], links[j]) == (int)j);

    CHECK(store_save(&s, path, NULL) == 0);
    const char *txt = read_file(path);
    CHECK(txt && strstr(txt, "  - `` C:\\a`b.txt ``"));
    CHECK(txt && strstr(txt, "  - `C:\\普通.txt`"));

    Store s2;
    memset(&s2, 0, sizeof(s2));
    CHECK(store_load(&s2, path, NULL) == 0);
    CHECK(s2.n == 1 && s2.items[0].nlinks == (int)(sizeof(links) / sizeof(links[0])));
    CHECK(strv_equal(s2.items[0].links, s2.items[0].nlinks, links, (int)(sizeof(links) / sizeof(links[0]))));
    store_free(&s);
    store_free(&s2);
}

/* ---------- 窗口位置行的兼容 ---------- */

static void test_window_line(const char *path)
{
    /* 上一版写出的 4 字段格式 */
    write_bytes(path, "# x\n\n<!-- 窗口: 1 2 3 4 -->\n\n- [ ] a\n");
    Store s;
    int pos[POS_N];
    memset(&s, 0, sizeof(s));
    CHECK(store_load(&s, path, pos) == 0);
    check_pos(pos, 1, 2, 3, 4, 0, -1);
    CHECK(s.n == 1);
    store_free(&s);

    /* 5 字段（有最大化标志、无 dpi） */
    write_bytes(path, "<!-- 窗口: 5 6 7 8 1 -->\n- [ ] a\n");
    memset(&s, 0, sizeof(s));
    CHECK(store_load(&s, path, pos) == 0);
    check_pos(pos, 5, 6, 7, 8, 1, -1);
    store_free(&s);

    /* 残缺 / 非法值不写入 */
    write_bytes(path, "<!-- 窗口: 1 2 0 4 -->\n");
    memset(&s, 0, sizeof(s));
    CHECK(store_load(&s, path, pos) == 0);
    check_pos(pos, -1, -1, -1, -1, -1, -1);
    store_free(&s);
}

/* ---------- 用户自己写的内容原样保留 ---------- */

static void test_foreign_preserved(const char *path)
{
    static const char *const pre0[] = { "## 工作", "一些说明", "", "第二段" };
    static const char *const pre1[] = { "中间备注" };
    static const char *const tail[] = { "## 末尾备注", "- 保持原样", "最后一行" };
    write_bytes(path,
        "# 我的标题\n"                                   /* 会被重新生成的标题 */
        "\n"
        "## 工作\n"                                     /* 第一条任务之前的内容 */
        "一些说明\n"
        "\n"
        "第二段\n"
        "\n"
        "- [ ] 写周报\n"
        "  > 周五前\n"
        "  - `C:\\a b.txt`\n"
        "\n"
        "中间备注\n"
        "\n"
        "* [X] 用星号和大写 X 的已完成任务\n"
        "\n"
        "## 末尾备注\n"                                 /* 所有任务之后的内容 */
        "- 保持原样\n"
        "最后一行\n");

    Store s;
    memset(&s, 0, sizeof(s));
    CHECK(store_load(&s, path, NULL) == 0);
    CHECK(s.n == 2);
    CHECK(s.title && strcmp(s.title, "# 我的标题") == 0);    /* 用户改过的标题被保留 */
    CHECK(strv_equal(s.items[0].pre, s.items[0].npre, pre0, 4));
    CHECK(strcmp(s.items[0].text, "写周报") == 0 && s.items[0].done == 0);
    CHECK(s.items[0].desc && strcmp(s.items[0].desc, "周五前") == 0);
    CHECK(s.items[0].nlinks == 1 && strcmp(s.items[0].links[0], "C:\\a b.txt") == 0);
    CHECK(strv_equal(s.items[1].pre, s.items[1].npre, pre1, 1));
    CHECK(strcmp(s.items[1].text, "用星号和大写 X 的已完成任务") == 0 && s.items[1].done == 1);
    CHECK(strv_equal(s.tail, s.ntail, tail, 3));

    /* 保存后内容都在，再读回来一致 */
    CHECK(store_save(&s, path, NULL) == 0);
    const char *txt = read_file(path);
    const char *need[] = { "## 工作", "一些说明", "第二段", "中间备注", "## 末尾备注", "- 保持原样", "最后一行" };
    for (size_t i = 0; i < sizeof(need) / sizeof(need[0]); i++)
        CHECK(txt && strstr(txt, need[i]));
    CHECK(txt && strncmp(txt, "# 我的标题\n\n", 10) == 0);
    CHECK(txt && strstr(txt, "## 工作\n一些说明\n\n第二段\n- [ ] 写周报\n"));

    Store s2;
    memset(&s2, 0, sizeof(s2));
    CHECK(store_load(&s2, path, NULL) == 0);
    check_items_equal(&s, &s2);
    CHECK(strv_equal(s2.items[0].pre, s2.items[0].npre, pre0, 4));
    CHECK(strv_equal(s2.items[1].pre, s2.items[1].npre, pre1, 1));
    CHECK(strv_equal(s2.tail, s2.ntail, tail, 3));

    /* 保存是幂等的：再存一次文件内容不变 */
    size_t first_len = txt ? strlen(txt) : 0;
    char *first = txt ? dup_str(txt) : NULL;
    CHECK(store_save(&s2, path, NULL) == 0);
    CHECK(first && read_file(path) && strcmp(first, read_file(path)) == 0);
    CHECK(strlen(read_file(path)) == first_len);
    free(first);

    store_free(&s);
    store_free(&s2);
}

/* 新增的任务排在最后一条任务之后、末尾的用户内容之前 */
static void test_add_before_tail(const char *path)
{
    write_bytes(path, "- [ ] a\n\n## 备注\n- 用户笔记\n");
    Store s;
    memset(&s, 0, sizeof(s));
    CHECK(store_load(&s, path, NULL) == 0);
    CHECK(s.n == 1 && s.ntail == 2);
    todo_add(&s, "新任务");
    CHECK(store_save(&s, path, NULL) == 0);
    const char *txt = read_file(path);
    CHECK(txt && strstr(txt, "- [ ] a\n\n- [ ] 新任务\n\n## 备注\n- 用户笔记\n"));
    store_free(&s);
}

/* 删除任务时，它前面的用户内容转给下一条 / 文件末尾 */
static void test_remove_keeps_pre(const char *path)
{
    write_bytes(path,
        "## 分类 A\n- [ ] a1\n- [ ] a2\n\n## 分类 B\n- [ ] b1\n\n## 尾部\n");
    Store s;
    memset(&s, 0, sizeof(s));
    CHECK(store_load(&s, path, NULL) == 0);
    CHECK(s.n == 3 && s.items[0].npre == 1 && s.items[2].npre == 1 && s.ntail == 1);

    static const char *const a[] = { "## 分类 A" };
    todo_remove(&s, 0);                        /* a1 没走，标题转给 a2 */
    CHECK(s.n == 2 && strcmp(s.items[0].text, "a2") == 0);
    CHECK(strv_equal(s.items[0].pre, s.items[0].npre, a, 1));

    static const char *const tail2[] = { "## 分类 B", "## 尾部" };
    todo_remove(&s, 1);                        /* 最后一条 b1：标题转到末尾 */
    CHECK(s.n == 1 && s.ntail == 2);
    CHECK(strv_equal(s.tail, s.ntail, tail2, 2));

    todo_remove(&s, 5);                        /* 越界忽略 */
    CHECK(s.n == 1);
    store_free(&s);
}

/* ---------- 任务块的边界 ---------- */

static void test_block_boundaries(const char *path)
{
    static const char *const pre_c[] = { "  - 普通文字" };
    write_bytes(path,
        "- [ ] A\n"
        "> 没有缩进，不算描述\n"                 /* 非缩进行结束任务块 */
        "\n"
        "  > 隔了空行，不算描述\n"
        "- [ ] B\n"
        "  > 真正的描述\n"
        "    - `D:\\x y.txt`\n"                  /* 缩进更深也是链接 */
        "  - 普通文字\n"                        /* 有缩进但不是链接：块结束 */
        "- [ ] C\n"
        "    - [ ] 缩进 4 格：代码块，不是任务\n"
        "nope\n");

    Store s;
    memset(&s, 0, sizeof(s));
    CHECK(store_load(&s, path, NULL) == 0);
    CHECK(s.n == 3);
    CHECK(strcmp(s.items[0].text, "A") == 0 && s.items[0].desc == NULL);
    CHECK(strv_equal(s.items[0].pre, s.items[0].npre, NULL, 0));
    CHECK(strcmp(s.items[1].text, "B") == 0);
    CHECK(s.items[1].desc && strcmp(s.items[1].desc, "真正的描述") == 0);
    CHECK(s.items[1].nlinks == 1 && strcmp(s.items[1].links[0], "D:\\x y.txt") == 0);
    CHECK(strv_equal(s.items[2].pre, s.items[2].npre, pre_c, 1));
    static const char *const tail[] = { "    - [ ] 缩进 4 格：代码块，不是任务", "nope" };
    CHECK(strv_equal(s.tail, s.ntail, tail, 2));

    /* A 与 B 之间的内容挂在 B 前面，不丢失；中间的空行也原样保留 */
    static const char *const pre_b[] = { "> 没有缩进，不算描述", "", "  > 隔了空行，不算描述" };
    CHECK(strv_equal(s.items[1].pre, s.items[1].npre, pre_b, 3));
    store_free(&s);
}

/* 任务标题可以是空的；空标题不破坏结构 */
static void test_empty_title(const char *path)
{
    write_bytes(path, "- [ ]\n- [x] \n  > 有描述\n");
    Store s;
    memset(&s, 0, sizeof(s));
    CHECK(store_load(&s, path, NULL) == 0);
    CHECK(s.n == 2 && s.items[0].text[0] == '\0' && s.items[1].done == 1);
    CHECK(s.items[1].desc && strcmp(s.items[1].desc, "有描述") == 0);
    CHECK(store_save(&s, path, NULL) == 0);
    const char *txt = read_file(path);
    /* 保存时规范化：每个任务块之后一个空行 */
    CHECK(txt && strstr(txt, "- [ ] \n\n- [x] \n  > 有描述\n\n"));
    store_free(&s);
}

/* ---------- 旧版与异常输入 ---------- */

static void test_legacy(const char *path)
{
    /* 兼容旧版 todos.txt 行格式（旧格式中反斜杠以 \\ 转义存储） */
    write_bytes(path,
        "#W 1 2 3 4\n"
        "#T\n"
        "d:1\n"
        "t:旧任务\n"
        "s:旧描述\n"
        "l:C:\\\\old.txt\n"
        "#T\n"
        "d:0\n"
        "t:第二个\\n任务\n");

    Store s;
    memset(&s, 0, sizeof(s));
    int pos[POS_N];
    CHECK(store_load(&s, path, pos) == 0);
    CHECK(s.n == 2);
    CHECK(s.items[0].done == 1);
    CHECK(strcmp(s.items[0].text, "旧任务") == 0);
    CHECK(s.items[0].desc && strcmp(s.items[0].desc, "旧描述") == 0);
    CHECK(s.items[0].nlinks == 1 && strcmp(s.items[0].links[0], "C:\\old.txt") == 0);
    CHECK(strcmp(s.items[1].text, "第二个\n任务") == 0);
    check_pos(pos, 1, 2, 3, 4, 0, -1);
    store_free(&s);
}

/* 文件是 CRLF 换行（例如用记事本编辑过） */
static void test_crlf_file(const char *path)
{
    write_bytes(path,
        "# 标题\r\n"
        "\r\n"
        "- [x] 已完成\r\n"
        "  > 描述一\r\n"
        "  >\r\n"
        "  - `C:\\a.txt`\r\n"
        "\r\n"
        "备注\r\n");
    Store s;
    memset(&s, 0, sizeof(s));
    CHECK(store_load(&s, path, NULL) == 0);
    CHECK(s.n == 1 && s.items[0].done == 1);
    CHECK(s.items[0].desc && strcmp(s.items[0].desc, "描述一\n") == 0);
    CHECK(s.items[0].nlinks == 1 && strcmp(s.items[0].links[0], "C:\\a.txt") == 0);
    CHECK(s.ntail == 1 && strcmp(s.tail[0], "备注") == 0);
    /* 旧版把描述行尾的 CR 当内容保留下来（写成 \r\r\n），现在规范化掉 */
    CHECK(store_save(&s, path, NULL) == 0);
    const char *txt = read_file(path);
    CHECK(txt && strchr(txt, '\r') == NULL);
    store_free(&s);
}

static void test_garbage(const char *path)
{
    /* 读不懂的文件：不产生任务，但内容原样保留，不会被清空 */
    static const char *const tail[] = { "garbage", "\xff\xfe random bytes", "<!-- 窗口: not numbers -->" };
    write_bytes(path, "garbage\n\xff\xfe random bytes\n<!-- 窗口: not numbers -->\n");
    Store s;
    memset(&s, 0, sizeof(s));
    int pos[POS_N];
    CHECK(store_load(&s, path, pos) == 0);
    CHECK(s.n == 0);
    check_pos(pos, -1, -1, -1, -1, -1, -1);
    CHECK(strv_equal(s.tail, s.ntail, tail, 3));
    CHECK(store_save(&s, path, NULL) == 0);
    const char *txt = read_file(path);
    CHECK(txt && strstr(txt, "garbage\n") && strstr(txt, "random bytes"));
    store_free(&s);
}

static void test_empty_and_missing(const char *path)
{
    Store s;
    int pos[POS_N];

    write_bytes(path, "");
    memset(&s, 0, sizeof(s));
    CHECK(store_load(&s, path, pos) == 0);
    CHECK(s.n == 0 && s.ntail == 0);
    check_pos(pos, -1, -1, -1, -1, -1, -1);
    store_free(&s);

    write_bytes(path, "\n\n\n");
    memset(&s, 0, sizeof(s));
    CHECK(store_load(&s, path, pos) == 0);
    CHECK(s.n == 0 && s.ntail == 0);
    store_free(&s);

    remove(path);
    memset(&s, 0, sizeof(s));
    CHECK(store_load(&s, path, pos) == -1);
    CHECK(s.n == 0);
    check_pos(pos, -1, -1, -1, -1, -1, -1);
    store_free(&s);

    /* 没有保存窗口位置时不写窗口行 */
    CHECK(todo_add(&s, "只有一条") == 0);
    CHECK(store_save(&s, path, NULL) == 0);
    const char *txt = read_file(path);
    CHECK(txt && strstr(txt, "<!--") == strstr(txt, "<!-- SimpleTodo"));
    store_free(&s);
}

static void test_remove(const char *path)
{
    Store s;
    memset(&s, 0, sizeof(s));
    todo_add(&s, "a");
    int b = todo_add(&s, "b");
    link_add(&s.items[b], "C:\\x");
    todo_add(&s, "c");
    todo_remove(&s, 1);
    CHECK(s.n == 2);
    CHECK(strcmp(s.items[0].text, "a") == 0);
    CHECK(strcmp(s.items[1].text, "c") == 0);
    /* 删除后保存加载，确认无残留 */
    CHECK(store_save(&s, path, NULL) == 0);
    Store s2;
    memset(&s2, 0, sizeof(s2));
    CHECK(store_load(&s2, path, NULL) == 0);
    CHECK(s2.n == 2);
    check_items_equal(&s, &s2);
    store_free(&s);
    store_free(&s2);
}

int main(void)
{
    char path[64];
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    snprintf(path, sizeof(path), "%s/simpletodo_test.md", tmp);
    remove(path);

    test_roundtrip(path);
    test_odd_links(path);
    test_window_line(path);
    test_foreign_preserved(path);
    test_add_before_tail(path);
    test_remove_keeps_pre(path);
    test_block_boundaries(path);
    test_empty_title(path);
    test_legacy(path);
    test_crlf_file(path);
    test_garbage(path);
    test_empty_and_missing(path);
    test_remove(path);

    remove(path);
    if (fails == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d test(s) FAILED\n", fails);
    return 1;
}
