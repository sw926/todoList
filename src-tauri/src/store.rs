//! 数据层:JSON 存储 + 跨进程文件锁 + 原子写。
//!
//! GUI 与 MCP 两个进程可能同时读写同一份数据,因此所有操作都遵循
//! 「加锁 → 从磁盘重读 → 修改 → 原子写(tmp + rename)→ 解锁」,
//! 不做常驻内存缓存,天然避免进程间数据不一致。

use std::fs::{self, File, OpenOptions};
use std::io::Read;
use std::path::PathBuf;
use std::thread::sleep;
use std::time::Duration;

use chrono::{DateTime, Local, NaiveDate, NaiveDateTime, TimeZone};
use fd_lock::RwLock;
use serde::{Deserialize, Serialize};
use uuid::Uuid;

/// 数据目录:Windows 为 %APPDATA%\todolist,macOS 开发环境为 ~/Library/Application Support/todolist
pub fn data_dir() -> PathBuf {
    dirs::data_dir()
        .unwrap_or_else(|| std::env::temp_dir().join("todolist"))
        .join("todolist")
}

/// 应用更名(Todo2 → TodoList)后的旧数据目录迁移:同级目录改名,数据无损
fn migrate_legacy_dir(new_dir: &std::path::Path) {
    if new_dir.exists() || !new_dir.parent().map(|p| p.is_dir()).unwrap_or(false) {
        return;
    }
    let legacy = new_dir.with_file_name("todo2");
    if legacy.is_dir() {
        let _ = fs::rename(&legacy, new_dir);
    }
}

// ---------- 数据模型 ----------

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct TodoImage {
    pub id: String,
    /// 相对于 images/ 目录的文件名
    pub file: String,
    pub added_at: DateTime<Local>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub enum ActionKind {
    OpenFolder,
    OpenFile,
    OpenTerminal,
    OpenLink,
}

impl ActionKind {
    pub fn parse(s: &str) -> Result<ActionKind, String> {
        serde_json::from_value(serde_json::Value::String(s.into()))
            .map_err(|_| format!("未知的操作类型: {s}(支持 openFolder/openFile/openTerminal/openLink)"))
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SpecialAction {
    pub id: String,
    pub kind: ActionKind,
    pub value: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Reminder {
    pub id: String,
    pub time: DateTime<Local>,
    /// 到期触发的时间;None 表示尚未触发
    pub fired_at: Option<DateTime<Local>>,
    /// 触发后置顶在首页,手动关闭后解除(保留 fired_at 历史)
    pub pinned: bool,
    pub pinned_at: Option<DateTime<Local>>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Todo {
    pub id: String,
    pub title: String,
    pub description: String,
    pub images: Vec<TodoImage>,
    pub actions: Vec<SpecialAction>,
    pub checked: bool,
    pub checked_at: Option<DateTime<Local>>,
    pub hidden: bool,
    pub created_at: DateTime<Local>,
    pub last_edited_at: DateTime<Local>,
    pub reminders: Vec<Reminder>,
    /// 列表分组所在天(YYYY-MM-DD),默认取创建日;跨天拖动会更新
    #[serde(default)]
    pub sort_day: String,
    /// 组内排序值,越小越靠前;勾选/隐藏不影响此值
    #[serde(default)]
    pub order: f64,
}

impl Todo {
    pub fn new(title: String, description: String) -> Todo {
        let now = Local::now();
        Todo {
            id: Uuid::now_v7().to_string(),
            title,
            description,
            images: vec![],
            actions: vec![],
            checked: false,
            checked_at: None,
            hidden: false,
            created_at: now,
            last_edited_at: now,
            reminders: vec![],
            sort_day: now.date_naive().format("%Y-%m-%d").to_string(),
            order: 0.0,
        }
    }

    /// 内容编辑(标题/描述/图片/操作/提醒)才更新最后编辑时间;勾选、隐藏属于状态变化,不算编辑
    pub fn touch(&mut self) {
        self.last_edited_at = Local::now();
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Settings {
    /// 点关闭按钮时隐藏到托盘(而不是退出)
    pub close_to_tray: bool,
    /// 开机自启
    pub autostart: bool,
    /// 界面主题: light / dark
    #[serde(default = "default_theme")]
    pub theme: String,
    /// 「在终端打开」使用的终端: auto / wt / cmd / powershell(后三项仅 Windows 生效)
    #[serde(default = "default_terminal")]
    pub terminal: String,
}

fn default_theme() -> String {
    "light".into()
}

fn default_terminal() -> String {
    "auto".into()
}

/// 终端选项白名单,设置与校验共用
pub const TERMINAL_CHOICES: [&str; 4] = ["auto", "wt", "cmd", "powershell"];

impl Default for Settings {
    fn default() -> Self {
        Settings {
            close_to_tray: true,
            autostart: false,
            theme: default_theme(),
            terminal: default_terminal(),
        }
    }
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub struct AppData {
    #[serde(default)]
    pub todos: Vec<Todo>,
    #[serde(default)]
    pub settings: Settings,
}

// ---------- 时间解析 ----------

/// 支持 "2026-01-01 09:30"、RFC3339、"2026-01-01"(默认 09:00)、datetime-local 的 "T" 分隔形式
pub fn parse_time(s: &str) -> Result<DateTime<Local>, String> {
    let s = s.trim();
    if let Ok(dt) = DateTime::parse_from_rfc3339(s) {
        return Ok(dt.with_timezone(&Local));
    }
    for fmt in ["%Y-%m-%dT%H:%M:%S", "%Y-%m-%dT%H:%M", "%Y-%m-%d %H:%M:%S", "%Y-%m-%d %H:%M"] {
        if let Ok(ndt) = NaiveDateTime::parse_from_str(s, fmt) {
            return Local
                .from_local_datetime(&ndt)
                .single()
                .ok_or_else(|| format!("本地时间不存在: {s}"));
        }
    }
    if let Ok(nd) = NaiveDate::parse_from_str(s, "%Y-%m-%d") {
        let ndt = nd.and_hms_opt(9, 0, 0).unwrap();
        return Local
            .from_local_datetime(&ndt)
            .single()
            .ok_or_else(|| format!("本地时间不存在: {s}"));
    }
    Err(format!(
        "无法解析时间: {s}(支持 2026-01-01 09:30、2026-01-01 或 RFC3339 格式)"
    ))
}

// ---------- 存储实现 ----------

#[derive(Clone)]
pub struct Store {
    dir: PathBuf,
}

impl Store {
    pub fn new() -> Store {
        Store::at(data_dir())
    }

    pub fn at(dir: PathBuf) -> Store {
        migrate_legacy_dir(&dir);
        let _ = fs::create_dir_all(&dir);
        let _ = fs::create_dir_all(dir.join("images"));
        let store = Store { dir };
        // 首次启动时初始化数据文件,保证文件监听与读取路径始终有效
        if !store.data_path().exists() {
            let _ = store.write_data(&AppData::default());
        }
        store.migrate();
        store
    }

    pub fn dir(&self) -> &PathBuf {
        &self.dir
    }

    pub fn images_dir(&self) -> PathBuf {
        self.dir.join("images")
    }

    fn data_path(&self) -> PathBuf {
        self.dir.join("todos.json")
    }

    fn lock_path(&self) -> PathBuf {
        self.dir.join("todos.lock")
    }

    /// 独立的 todos.lock 做进程间互斥,避免锁住数据文件本身导致 rename 失败
    fn with_lock<T>(&self, f: impl FnOnce() -> T) -> T {
        let lock_file = OpenOptions::new()
            .create(true)
            .truncate(false)
            .write(true)
            .open(self.lock_path())
            .expect("无法打开锁文件 todos.lock");
        let mut lock = RwLock::new(lock_file);
        let guard = lock.write().expect("无法获取数据锁");
        let out = f();
        drop(guard);
        out
    }

    pub fn read(&self) -> Result<AppData, String> {
        self.with_lock(|| {
            let path = self.data_path();
            if !path.exists() {
                return Ok(AppData::default());
            }
            let mut buf = String::new();
            File::open(&path)
                .and_then(|mut f| f.read_to_string(&mut buf))
                .map_err(|e| format!("读取数据失败: {e}"))?;
            serde_json::from_str(&buf).map_err(|e| format!("解析 todos.json 失败: {e}"))
        })
    }

    /// 原子写:先写临时文件再 rename;Windows 上目标文件可能被并发的读短暂占用,write_unlocked 内部会重试
    fn write_data(&self, data: &AppData) -> Result<(), String> {
        self.with_lock(|| write_unlocked(&self.dir, data))
    }

    /// 标准变更流程:加锁 → 从磁盘读最新 → 应用修改 → 原子写回
    pub fn mutate<T>(
        &self,
        f: impl FnOnce(&mut AppData) -> Result<T, String>,
    ) -> Result<T, String> {
        self.with_lock(|| {
            let mut data = {
                let path = self.data_path();
                if path.exists() {
                    let mut buf = String::new();
                    File::open(&path)
                        .and_then(|mut f| f.read_to_string(&mut buf))
                        .map_err(|e| format!("读取数据失败: {e}"))?;
                    serde_json::from_str(&buf).map_err(|e| format!("解析 todos.json 失败: {e}"))?
                } else {
                    AppData::default()
                }
            };
            let out = f(&mut data)?;
            write_unlocked(&self.dir, &data)?;
            Ok(out)
        })
    }

    /// 从 images 目录解析图片路径;file 必须是纯文件名,防止路径穿越
    pub fn image_path(&self, file: &str) -> Result<PathBuf, String> {
        if file.contains('/') || file.contains('\\') || file.contains("..") || file.is_empty() {
            return Err("非法的图片文件名".into());
        }
        Ok(self.images_dir().join(file))
    }

    /// 旧数据迁移:为缺少 sortDay/order 的待办补齐分组与组内顺序。
    /// 组内顺序沿用旧列表视觉 —— 创建时间新的在前;只在有缺失时写盘。
    fn migrate(&self) {
        let needs = match self.read() {
            Ok(d) => d.todos.iter().any(|t| t.sort_day.is_empty()),
            Err(_) => false,
        };
        if !needs {
            return;
        }
        let _ = self.mutate(|d| {
            for t in &mut d.todos {
                if t.sort_day.is_empty() {
                    t.sort_day = t.created_at.date_naive().format("%Y-%m-%d").to_string();
                }
            }
            let mut days: Vec<String> =
                d.todos.iter().map(|t| t.sort_day.clone()).collect();
            days.sort();
            days.dedup();
            for day in days {
                let mut members: Vec<usize> = d
                    .todos
                    .iter()
                    .enumerate()
                    .filter(|(_, t)| t.sort_day == day)
                    .map(|(i, _)| i)
                    .collect();
                // 创建时间新的在前,对应更小的 order
                members.sort_by(|&a, &b| d.todos[b].created_at.cmp(&d.todos[a].created_at));
                for (order, idx) in members.iter().enumerate() {
                    d.todos[*idx].order = order as f64;
                }
            }
            Ok(())
        });
    }
}

/// 不加锁的写(供已持锁的上下文使用)
fn write_unlocked(dir: &PathBuf, data: &AppData) -> Result<(), String> {
    let json = serde_json::to_string_pretty(data).map_err(|e| e.to_string())?;
    let tmp = dir.join("todos.json.tmp");
    let mut last_err = None;
    for _ in 0..20 {
        let r = fs::write(&tmp, json.as_bytes())
            .and_then(|_| fs::rename(&tmp, dir.join("todos.json")));
        match r {
            Ok(()) => return Ok(()),
            Err(e) => {
                last_err = Some(e);
                sleep(Duration::from_millis(25));
            }
        }
    }
    Err(format!(
        "写入数据失败: {}",
        last_err.map(|e| e.to_string()).unwrap_or_default()
    ))
}

// ---------- 常用变更助手 ----------

pub fn find_todo_mut<'a>(data: &'a mut AppData, id: &str) -> Result<&'a mut Todo, String> {
    data.todos
        .iter_mut()
        .find(|t| t.id == id)
        .ok_or_else(|| format!("未找到待办: {id}"))
}

/// 时间戳格式化,用于通知等后端展示
pub fn fmt_time(t: &DateTime<Local>) -> String {
    t.format("%Y-%m-%d %H:%M").to_string()
}

/// 校验 sort_day 形如 YYYY-MM-DD
pub fn valid_day(s: &str) -> bool {
    chrono::NaiveDate::parse_from_str(s, "%Y-%m-%d").is_ok()
}

/// 计算某天组内「插到最顶」的 order 值(比现有最小值再小 1)
pub fn order_top_of(d: &AppData, day: &str) -> f64 {
    let min = d
        .todos
        .iter()
        .filter(|t| t.sort_day == day)
        .map(|t| t.order)
        .fold(f64::INFINITY, f64::min);
    if min.is_finite() {
        min - 1.0
    } else {
        0.0
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_migrate_legacy_dir() {
        let base = std::env::temp_dir().join(format!("todo2-dir-{}", Uuid::now_v7()));
        let legacy = base.join("todo2");
        fs::create_dir_all(&legacy).unwrap();
        fs::write(
            legacy.join("todos.json"),
            r#"{"todos":[],"settings":{"closeToTray":true,"autostart":false}}"#,
        )
        .unwrap();
        let new_dir = base.join("todolist");
        let store = Store::at(new_dir.clone());
        assert!(new_dir.is_dir());
        assert!(!legacy.exists(), "旧目录应已改名");
        assert_eq!(store.read().unwrap().todos.len(), 0);
        std::fs::remove_dir_all(base).ok();
    }

    #[test]
    fn test_parse_time() {
        assert!(parse_time("2026-01-01 09:30").is_ok());
        assert!(parse_time("2026-01-01T09:30").is_ok());
        assert!(parse_time("2026-01-01T09:30:00+08:00").is_ok());
        assert!(parse_time("2026-01-01").is_ok());
        assert!(parse_time("not a time").is_err());
    }

    #[test]
    fn test_store_roundtrip() {
        let dir = std::env::temp_dir().join(format!("todo2-test-{}", Uuid::now_v7()));
        let store = Store::at(dir.clone());
        let todo = Todo::new("测试".into(), "描述".into());
        store.mutate(|d| {
            d.todos.push(todo.clone());
            Ok(())
        }).unwrap();
        let data = store.read().unwrap();
        assert_eq!(data.todos.len(), 1);
        assert_eq!(data.todos[0].title, "测试");
        assert_eq!(data.todos[0].created_at, todo.created_at);
        assert!(!data.todos[0].sort_day.is_empty());
        std::fs::remove_dir_all(dir).ok();
    }

    #[test]
    fn test_migrate_fills_sort_fields() {
        let dir = std::env::temp_dir().join(format!("todo2-mig-{}", Uuid::now_v7()));
        fs::create_dir_all(&dir).unwrap();
        // 模拟不含 sortDay/order 的旧版本数据
        fs::write(
            dir.join("todos.json"),
            r#"{"todos":[{"id":"1","title":"旧A","description":"","images":[],"actions":[],
            "checked":false,"checkedAt":null,"hidden":false,
            "createdAt":"2026-01-01T10:00:00+08:00","lastEditedAt":"2026-01-01T10:00:00+08:00",
            "reminders":[]},{"id":"2","title":"旧B","description":"","images":[],"actions":[],
            "checked":false,"checkedAt":null,"hidden":false,
            "createdAt":"2026-01-01T12:00:00+08:00","lastEditedAt":"2026-01-01T12:00:00+08:00",
            "reminders":[]}],"settings":{"closeToTray":true,"autostart":false}}"#,
        )
        .unwrap();
        let store = Store::at(dir.clone());
        let data = store.read().unwrap();
        assert_eq!(data.todos[0].sort_day, "2026-01-01");
        assert_eq!(data.todos[1].sort_day, "2026-01-01");
        // 创建晚的(旧B)排前面 → order 更小
        assert_eq!(data.todos[1].order, 0.0); // 旧B 12:00
        assert_eq!(data.todos[0].order, 1.0); // 旧A 10:00
        std::fs::remove_dir_all(dir).ok();
    }
}
