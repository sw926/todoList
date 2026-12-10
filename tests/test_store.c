/* test_store.c — 数据存储层单元测试（原生编译运行，验证存取/转义/边界） */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/store.h"

static int fails = 0;

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); fails++; } \
} while (0)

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

static void test_roundtrip(const char *path)
{
    Store s;
    memset(&s, 0, sizeof(s));

    int i1 = todo_add(&s, "买牛奶");
    s.items[i1].done = 1;

    int i2 = todo_add(&s, "Fix bug C:\\Users\\sun\\file.txt");
    set_desc(&s.items[i2], "第一行\n第二行\r\n带反斜杠 \\ 引号 \" 中文 🎉");
    link_add(&s.items[i2], "C:\\Program Files (x86)\\Some App");
    link_add(&s.items[i2], "D:/x y/z 文件夹/");
    link_add(&s.items[i2], "/Users/sunwei/Develop");

    int i3 = todo_add(&s, "空详情任务");
    (void)i3;

    int pos[4] = { 100, 200, 420, 640 };
    CHECK(store_save(&s, path, pos) == 0);

    Store s2;
    memset(&s2, 0, sizeof(s2));
    int pos2[4];
    CHECK(store_load(&s2, path, pos2) == 0);
    CHECK(s2.n == s.n);
    for (int i = 0; i < s.n; i++)
        CHECK(todo_equal(&s.items[i], &s2.items[i]));
    CHECK(pos2[0] == 100 && pos2[1] == 200 && pos2[2] == 420 && pos2[3] == 640);

    store_free(&s);
    store_free(&s2);
}

static void test_missing(const char *path)
{
    Store s;
    int pos[4];
    CHECK(store_load(&s, path, pos) == -1);
    CHECK(s.n == 0);
    CHECK(pos[0] == -1);
    store_free(&s);
}

static void test_garbage(const char *path)
{
    FILE *f = fopen(path, "wb");
    fprintf(f, "garbage\n\xff\xfe random bytes\n#W not numbers\n");
    fclose(f);
    Store s;
    memset(&s, 0, sizeof(s));
    int pos[4];
    CHECK(store_load(&s, path, pos) == 0);
    CHECK(s.n == 0);
    CHECK(pos[0] == -1);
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
    CHECK(todo_equal(&s.items[1], &s2.items[1]));
    store_free(&s);
    store_free(&s2);
}

int main(void)
{
    const char *p1 = "/tmp/simpletodo_test1.txt";
    const char *p2 = "/tmp/simpletodo_test2.txt";
    const char *p3 = "/tmp/simpletodo_test3.txt";
    const char *p4 = "/tmp/simpletodo_test4.txt";
    remove(p1); remove(p2); remove(p3); remove(p4);

    test_roundtrip(p1);
    test_missing(p2);
    test_garbage(p3);
    test_remove(p4);

    remove(p1); remove(p2); remove(p3); remove(p4);
    if (fails == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d test(s) FAILED\n", fails);
    return 1;
}
