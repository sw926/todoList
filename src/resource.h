/* resource.h — 资源 ID：main.c 与 res.rc 共用 */
#ifndef RESOURCE_H
#define RESOURCE_H

#define IDI_APP              1     /* 程序图标（最低的图标 ID，任务栏/资源管理器用它） */
#define IDR_MANIFEST_APP     1     /* RT_MANIFEST #1：加载器自动激活，不含公共控件依赖 */
#define IDR_MANIFEST_COMCTL  2     /* RT_MANIFEST #2：公共控件 v6 依赖，运行时 CreateActCtx */

#define IDD_ADD              101
#define IDD_DETAIL           102

#define IDC_LIST            1001
#define IDC_BTN_ADD         1002
#define IDC_EMPTY           1003
#define IDC_HINT            1004

#define IDC_ADD_LABEL       1101
#define IDC_ADD_EDIT        2201

#define IDC_HDR             2301
#define IDC_DESC_EDIT       2302
#define IDC_LINKVIEW        2303
#define IDC_BTN_ADDFILE     2304
#define IDC_BTN_ADDFOLDER   2305

#define IDC_LABEL           (-1)  /* 只作标签、不需要 ID 的静态控件 */

#endif
