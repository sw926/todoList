/* store.h — SimpleTodo 数据存储层（纯 C，跨平台）
 *
 * 数据文件为 Markdown（todo.md）：
 *   "- [ ]" / "- [x]"   任务
 *   "  > "              任务的详细描述（紧跟在任务行后面）
 *   "  - `路径`"         任务的资料链接
 * 文件里其他内容（用户自己写的标题、备注等）不属于任何任务块，
 * 会原样保留并在保存时写回。兼容读取旧版 todos.txt。
 */
#ifndef STORE_H
#define STORE_H

#define POS_N 6 /* 窗口位置字段：x y w h 最大化标志 记录时的 dpi */

typedef struct {
    int done;      /* 是否已完成（勾选） */
    char *text;    /* 一句话描述（UTF-8，单行） */
    char *desc;    /* 详细描述（UTF-8，\n 换行；NULL 表示为空） */
    char **links;  /* 资料链接：本地文件/文件夹路径数组 */
    int nlinks;
    char **pre;    /* 这条任务之前、不属于任何任务块的行（用户自己的内容） */
    int npre;
} Todo;

typedef struct {
    char *title; /* 文件标题行（如 "# 待办清单"）；NULL 表示用默认标题 */
    Todo *items;
    int n, cap;
    char **tail; /* 最后一条任务之后、不属于任何任务块的行 */
    int ntail;
} Store;

/* 加载数据文件。文件不存在返回 -1（视为空库），成功 0，读取失败 -2。
 * pos_out 不为 NULL 时写入文件头保存的窗口位置，没有则全为 -1。 */
int store_load(Store *st, const char *path_utf8, int pos_out[POS_N]);

/* 保存数据文件（原子性：先写 .tmp，再替换）。pos_in 不为 NULL 时把窗口位置写进文件头。 */
int store_save(const Store *st, const char *path_utf8, const int pos_in[POS_N]);

/* 释放全部内存 */
void store_free(Store *st);

/* 新增一条待办（追加到末尾），返回其索引，失败 -1 */
int todo_add(Store *st, const char *text);

/* 删除索引 idx 的待办。它前面承载的用户内容转给下一条任务（没有下一条则转到文件末尾）。 */
void todo_remove(Store *st, int idx);

/* 向待办追加一条链接（复制字符串），返回新链接索引，失败 -1 */
int link_add(Todo *t, const char *path);

#endif
