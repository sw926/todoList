/* store.h — SimpleTodo 数据存储层（纯 C，跨平台）
 *
 * 数据文件为 Markdown（todo.md）："- [ ]"/"- [x]" 任务、
 * "  > " 详细描述、"- `路径`" 资料链接；兼容读取旧版 todos.txt。
 */
#ifndef STORE_H
#define STORE_H

/* 单条待办 */
typedef struct {
    int done;          /* 是否已完成（勾选） */
    char *text;        /* 一句话描述（UTF-8） */
    char *desc;        /* 详细描述（UTF-8，可含换行；NULL 表示为空） */
    char **links;      /* 资料链接：本地文件/文件夹路径数组 */
    int nlinks;
} Todo;

typedef struct {
    Todo *items;
    int n, cap;
} Store;

/* 加载数据文件。文件不存在返回 -1（视为空库），成功 0，其他错误 -2。
 * pos_out 不为 NULL 时，写入文件头部保存的窗口位置 [x,y,w,h]，没有则全为 -1。 */
int store_load(Store *st, const char *path_utf8, int pos_out[4]);

/* 保存数据文件（原子性：先写 .tmp，再替换）。pos_in 不为 NULL 时把窗口位置写进文件头。 */
int store_save(const Store *st, const char *path_utf8, const int pos_in[4]);

/* 释放全部内存 */
void store_free(Store *st);

/* 新增一条待办，返回其索引 */
int todo_add(Store *st, const char *text);

/* 删除索引 idx 的待办 */
void todo_remove(Store *st, int idx);

/* 向待办追加一条链接（复制字符串），返回新链接索引 */
int link_add(Todo *t, const char *path);

#endif
