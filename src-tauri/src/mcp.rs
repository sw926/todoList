//! MCP server(rmcp 3.x stdio):`TodoList mcp` 子命令启动,供 agent 调用。
//!
//! 与 GUI 进程共享同一份 Store(JSON + 文件锁),GUI 侧的文件监听会
//! 实时感知这里的变更。工具集刻意**不提供任何删除操作** —— 待办只能
//! 勾选或隐藏,与应用的交互原则保持一致。
//!
//! rmcp 3.x 的组织方式:`#[tool_router]` 标注在固有 impl 块上收集工具,
//! `#[tool_handler]` 标注在 `impl ServerHandler` 上生成 call_tool/list_tools;
//! 工具入参通过 `Parameters<T>` 提取器从 JSON arguments 反序列化。

use rmcp::{
    handler::server::wrapper::Parameters,
    model::{CallToolResult, ContentBlock, Implementation, ServerCapabilities, ServerConfig},
    schemars,
    tool, tool_handler, tool_router,
    ErrorData as McpError, ServerHandler, ServiceExt,
};
use serde::Serialize;
use uuid::Uuid;

use crate::store::{
    find_todo_mut, fmt_time, order_top_of, parse_time, ActionKind, Reminder, SpecialAction, Store,
    Todo,
};

// ---------- 工具入参结构(字段 doc 注释会成为 JSON Schema 描述) ----------

#[derive(Debug, Clone, serde::Deserialize, schemars::JsonSchema)]
#[serde(rename_all = "camelCase")]
struct ListTodosParams {
    /// 筛选: active(默认,未完成且未隐藏) / checked / hidden / pinned / all
    filter: Option<String>,
}

#[derive(Debug, Clone, serde::Deserialize, schemars::JsonSchema)]
#[serde(rename_all = "camelCase")]
struct IdParams {
    /// 待办 ID
    id: String,
}

#[derive(Debug, Clone, serde::Deserialize, schemars::JsonSchema)]
#[serde(rename_all = "camelCase")]
struct AddTodoParams {
    /// 待办标题
    title: String,
    /// 文本描述(可选)
    description: Option<String>,
    /// 提醒时间,如 2026-01-01 09:30 / 2026-01-01 / RFC3339(可选)
    reminder_time: Option<String>,
    /// 随待办创建的特殊操作(可选)
    actions: Option<Vec<McpActionSpec>>,
}

#[derive(Debug, Clone, serde::Deserialize, schemars::JsonSchema)]
#[serde(rename_all = "camelCase")]
struct UpdateTodoParams {
    /// 待办 ID
    id: String,
    /// 新标题(可选)
    title: Option<String>,
    /// 新描述(可选)
    description: Option<String>,
}

#[derive(Debug, Clone, serde::Deserialize, schemars::JsonSchema)]
#[serde(rename_all = "camelCase")]
struct AddReminderParams {
    /// 待办 ID
    todo_id: String,
    /// 提醒时间:2026-01-01 09:30 / 2026-01-01 / RFC3339
    time: String,
}

#[derive(Debug, Clone, serde::Deserialize, schemars::JsonSchema)]
#[serde(rename_all = "camelCase")]
struct RemoveReminderParams {
    /// 待办 ID
    todo_id: String,
    /// 提醒 ID
    reminder_id: String,
}

#[derive(Debug, Clone, serde::Deserialize, schemars::JsonSchema)]
#[serde(rename_all = "camelCase")]
struct DismissPinParams {
    /// 待办 ID
    todo_id: String,
    /// 提醒 ID;缺省时关闭该待办的全部置顶
    reminder_id: Option<String>,
}

#[derive(Debug, Clone, serde::Deserialize, schemars::JsonSchema)]
#[serde(rename_all = "camelCase")]
struct AddActionParams {
    /// 待办 ID
    todo_id: String,
    /// 操作类型: openFolder / openFile / openTerminal / openLink
    kind: String,
    /// 操作目标:路径或链接
    value: String,
}

/// 随 add_todo 附带创建的操作描述
#[derive(Debug, Clone, serde::Deserialize, schemars::JsonSchema)]
#[serde(rename_all = "camelCase")]
pub struct McpActionSpec {
    /// 操作类型: openFolder(打开文件夹) / openFile(打开文件) / openTerminal(在终端打开目录) / openLink(打开链接)
    pub kind: String,
    /// 操作目标: 文件夹绝对路径 / 文件绝对路径 / 终端工作目录绝对路径 / 链接 URL
    pub value: String,
}

// ---------- 输出助手 ----------

fn ok_json<T: Serialize>(v: &T) -> Result<CallToolResult, McpError> {
    let s = serde_json::to_string_pretty(v)
        .map_err(|e| McpError::internal_error(format!("序列化结果失败: {e}"), None))?;
    Ok(CallToolResult::success(vec![ContentBlock::text(s)]))
}

fn err(e: String) -> McpError {
    McpError::invalid_params(e, None)
}

pub struct TodoMcp {
    store: Store,
}

#[tool_router]
impl TodoMcp {
    pub fn new(store: Store) -> TodoMcp {
        TodoMcp { store }
    }

    #[tool(description = "列出待办。filter 可选: active(默认,未完成且未隐藏) / checked(已完成) / hidden(已隐藏) / pinned(有置顶提醒) / all(全部)")]
    fn list_todos(
        &self,
        Parameters(p): Parameters<ListTodosParams>,
    ) -> Result<CallToolResult, McpError> {
        let data = self.store.read().map_err(err)?;
        let filter = p.filter.unwrap_or_else(|| "active".into());
        let mut list: Vec<&Todo> = match filter.as_str() {
            "all" => data.todos.iter().collect(),
            "active" => data.todos.iter().filter(|t| !t.checked && !t.hidden).collect(),
            "checked" => data.todos.iter().filter(|t| t.checked).collect(),
            "hidden" => data.todos.iter().filter(|t| t.hidden).collect(),
            "pinned" => data
                .todos
                .iter()
                .filter(|t| t.reminders.iter().any(|r| r.pinned))
                .collect(),
            other => return Err(err(format!("未知 filter: {other}"))),
        };
        list.sort_by(|a, b| b.created_at.cmp(&a.created_at));
        // 列表场景输出摘要,避免过长;详情用 get_todo
        let summaries: Vec<serde_json::Value> = list
            .iter()
            .map(|t| {
                serde_json::json!({
                    "id": t.id,
                    "title": t.title,
                    "checked": t.checked,
                    "hidden": t.hidden,
                    "sortDay": t.sort_day,
                    "createdAt": fmt_time(&t.created_at),
                    "lastEditedAt": fmt_time(&t.last_edited_at),
                    "checkedAt": t.checked_at.as_ref().map(fmt_time),
                    "descriptionPreview": if t.description.chars().count() > 80 {
                        format!("{}…", t.description.chars().take(80).collect::<String>())
                    } else {
                        t.description.clone()
                    },
                    "upcomingReminders": t.reminders.iter()
                        .filter(|r| r.fired_at.is_none())
                        .map(|r| fmt_time(&r.time))
                        .collect::<Vec<_>>(),
                    "pinnedReminders": t.reminders.iter().filter(|r| r.pinned).count(),
                })
            })
            .collect();
        ok_json(&summaries)
    }

    #[tool(description = "获取待办完整详情(含描述、图片列表、操作、提醒与时间线)")]
    fn get_todo(&self, Parameters(p): Parameters<IdParams>) -> Result<CallToolResult, McpError> {
        let data = self.store.read().map_err(err)?;
        let todo = data
            .todos
            .iter()
            .find(|t| t.id == p.id)
            .ok_or_else(|| err(format!("未找到待办: {}", p.id)))?;
        ok_json(todo)
    }

    #[tool(description = "新增待办,可同时附描述、提醒时间和特殊操作")]
    fn add_todo(
        &self,
        Parameters(p): Parameters<AddTodoParams>,
    ) -> Result<CallToolResult, McpError> {
        let title = p.title.trim().to_string();
        if title.is_empty() {
            return Err(err("标题不能为空".into()));
        }
        let reminder = match p.reminder_time.as_deref().map(parse_time) {
            Some(Ok(t)) => Some(Reminder {
                id: Uuid::now_v7().to_string(),
                time: t,
                fired_at: None,
                pinned: false,
                pinned_at: None,
            }),
            Some(Err(e)) => return Err(err(e)),
            None => None,
        };
        let mut parsed_actions = Vec::new();
        for spec in p.actions.unwrap_or_default() {
            let kind = ActionKind::parse(&spec.kind).map_err(err)?;
            let value = spec.value.trim().to_string();
            if value.is_empty() {
                return Err(err("操作目标不能为空".into()));
            }
            parsed_actions.push(SpecialAction { id: Uuid::now_v7().to_string(), kind, value });
        }
        let mut todo = Todo::new(title, p.description.unwrap_or_default());
        if let Some(r) = reminder {
            todo.reminders.push(r);
        }
        todo.actions.append(&mut parsed_actions);
        let created = todo.clone();
        let t = created;
        let out = self
            .store
            .mutate(move |d| {
                // 与 GUI 一致:新待办插到今天分组的最顶部
                let mut t = t;
                t.order = order_top_of(d, &t.sort_day);
                d.todos.push(t.clone());
                Ok(t)
            })
            .map_err(err)?;
        ok_json(&out)
    }

    #[tool(description = "更新待办的标题和/或描述")]
    fn update_todo(
        &self,
        Parameters(p): Parameters<UpdateTodoParams>,
    ) -> Result<CallToolResult, McpError> {
        let out = self
            .store
            .mutate(move |d| {
                let t = find_todo_mut(d, &p.id)?;
                if let Some(title) = p.title {
                    let title = title.trim().to_string();
                    if title.is_empty() {
                        return Err("标题不能为空".into());
                    }
                    if t.title != title {
                        t.title = title;
                        t.touch();
                    }
                }
                if let Some(description) = p.description {
                    if t.description != description {
                        t.description = description;
                        t.touch();
                    }
                }
                Ok(t.clone())
            })
            .map_err(err)?;
        ok_json(&out)
    }

    #[tool(description = "勾选完成待办(显示删除线)")]
    fn check_todo(&self, Parameters(p): Parameters<IdParams>) -> Result<CallToolResult, McpError> {
        self.set_checked(p.id, true)
    }

    #[tool(description = "取消勾选待办")]
    fn uncheck_todo(&self, Parameters(p): Parameters<IdParams>) -> Result<CallToolResult, McpError> {
        self.set_checked(p.id, false)
    }

    #[tool(description = "隐藏已完成的待办(不删除,可在隐藏列表中查看/恢复)")]
    fn hide_todo(&self, Parameters(p): Parameters<IdParams>) -> Result<CallToolResult, McpError> {
        let out = self
            .store
            .mutate(move |d| {
                let t = find_todo_mut(d, &p.id)?;
                t.hidden = true;
                Ok(t.clone())
            })
            .map_err(err)?;
        ok_json(&out)
    }

    #[tool(description = "把隐藏的待办恢复到主列表")]
    fn unhide_todo(&self, Parameters(p): Parameters<IdParams>) -> Result<CallToolResult, McpError> {
        let out = self
            .store
            .mutate(move |d| {
                let t = find_todo_mut(d, &p.id)?;
                t.hidden = false;
                Ok(t.clone())
            })
            .map_err(err)?;
        ok_json(&out)
    }

    #[tool(description = "给待办添加提醒,time 支持 2026-01-01 09:30 / 2026-01-01 / RFC3339")]
    fn add_reminder(
        &self,
        Parameters(p): Parameters<AddReminderParams>,
    ) -> Result<CallToolResult, McpError> {
        let t = parse_time(&p.time).map_err(err)?;
        let reminder = Reminder {
            id: Uuid::now_v7().to_string(),
            time: t,
            fired_at: None,
            pinned: false,
            pinned_at: None,
        };
        let todo_id = p.todo_id.clone();
        let out = self
            .store
            .mutate(move |d| {
                let todo = find_todo_mut(d, &todo_id)?;
                todo.reminders.push(reminder);
                todo.touch();
                Ok(todo.clone())
            })
            .map_err(err)?;
        ok_json(&out)
    }

    #[tool(description = "移除未触发的提醒(已触发的提醒保留历史,请用 dismiss_pin)")]
    fn remove_reminder(
        &self,
        Parameters(p): Parameters<RemoveReminderParams>,
    ) -> Result<CallToolResult, McpError> {
        let out = self
            .store
            .mutate(move |d| {
                let todo = find_todo_mut(d, &p.todo_id)?;
                let Some(pos) = todo.reminders.iter().position(|r| r.id == p.reminder_id) else {
                    return Err(format!("未找到提醒: {}", p.reminder_id));
                };
                if todo.reminders[pos].fired_at.is_some() {
                    return Err("已触发的提醒不能移除,请用 dismiss_pin 关闭置顶".into());
                }
                todo.reminders.remove(pos);
                todo.touch();
                Ok(todo.clone())
            })
            .map_err(err)?;
        ok_json(&out)
    }

    #[tool(description = "关闭置顶提醒(解除首页置顶,保留提醒历史);reminder_id 缺省时关闭该待办的全部置顶")]
    fn dismiss_pin(
        &self,
        Parameters(p): Parameters<DismissPinParams>,
    ) -> Result<CallToolResult, McpError> {
        let out = self
            .store
            .mutate(move |d| {
                let todo = find_todo_mut(d, &p.todo_id)?;
                let mut n = 0;
                for r in todo.reminders.iter_mut() {
                    if r.pinned && p.reminder_id.as_deref().map_or(true, |rid| rid == r.id) {
                        r.pinned = false;
                        r.pinned_at = None;
                        n += 1;
                    }
                }
                if n == 0 {
                    return Err("没有可关闭的置顶提醒".into());
                }
                Ok(todo.clone())
            })
            .map_err(err)?;
        ok_json(&out)
    }

    #[tool(description = "给待办添加特殊操作。kind: openFolder / openFile / openTerminal / openLink;value 为目标路径或链接")]
    fn add_action(
        &self,
        Parameters(p): Parameters<AddActionParams>,
    ) -> Result<CallToolResult, McpError> {
        let kind = ActionKind::parse(&p.kind).map_err(err)?;
        let value = p.value.trim().to_string();
        if value.is_empty() {
            return Err(err("操作目标不能为空".into()));
        }
        let action = SpecialAction { id: Uuid::now_v7().to_string(), kind, value };
        let todo_id = p.todo_id.clone();
        let out = self
            .store
            .mutate(move |d| {
                let todo = find_todo_mut(d, &todo_id)?;
                todo.actions.push(action);
                todo.touch();
                Ok(todo.clone())
            })
            .map_err(err)?;
        ok_json(&out)
    }

    /// 非工具的内部助手:check/uncheck 共用
    fn set_checked(&self, id: String, checked: bool) -> Result<CallToolResult, McpError> {
        let out = self
            .store
            .mutate(move |d| {
                let t = find_todo_mut(d, &id)?;
                t.checked = checked;
                t.checked_at = checked.then(chrono::Local::now);
                Ok(t.clone())
            })
            .map_err(err)?;
        ok_json(&out)
    }
}

#[tool_handler]
impl ServerHandler for TodoMcp {
    fn get_info(&self) -> ServerConfig {
        ServerConfig::new(ServerCapabilities::builder().enable_tools().build())
            .with_instructions(
                "TodoList 待办清单。待办不可删除,只能勾选完成或隐藏;提醒到期后 GUI 会弹系统通知并置顶在首页。",
            )
            .with_server_info(Implementation::new("todolist", env!("CARGO_PKG_VERSION")))
    }
}

/// MCP 入口:stdio 传输,客户端断开(EOF)即退出
pub fn run_mcp() {
    let rt = tokio::runtime::Builder::new_multi_thread()
        .enable_all()
        .build()
        .expect("无法创建 tokio 运行时");
    rt.block_on(async {
        let server = TodoMcp::new(Store::new());
        match server.serve(rmcp::transport::stdio()).await {
            Ok(service) => {
                let _ = service.waiting().await;
            }
            Err(e) => eprintln!("MCP server 启动失败: {e}"),
        }
    });
}
