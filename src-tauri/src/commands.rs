//! Tauri IPC 命令:前端 ↔ 后端的所有交互入口。
//! 每个变更命令返回后,数据已落盘;前端同时会收到 store-changed 事件。

use std::io::Cursor;
use std::path::PathBuf;

use base64::engine::general_purpose::STANDARD as B64;
use base64::Engine;
use chrono::Local;
use tauri::{AppHandle, State};
use tauri_plugin_autostart::ManagerExt as AutostartManagerExt;
use tauri_plugin_dialog::DialogExt;
use tauri_plugin_opener::OpenerExt;
use uuid::Uuid;

use crate::store::{
    find_todo_mut, order_top_of, parse_time, valid_day, ActionKind, AppData, Reminder, Settings,
    SpecialAction, Store, Todo, TodoImage, TERMINAL_CHOICES,
};

fn now() -> chrono::DateTime<Local> {
    Local::now()
}

// ---------- 基础 ----------

#[tauri::command]
pub async fn list_all(store: State<'_, Store>) -> Result<AppData, String> {
    store.read()
}

#[tauri::command]
pub async fn get_meta(store: State<'_, Store>) -> Result<serde_json::Value, String> {
    Ok(serde_json::json!({
        "dataDir": store.dir().display().to_string(),
        "version": env!("CARGO_PKG_VERSION"),
    }))
}

// ---------- 待办 CRUD(刻意不提供任何删除命令,只能隐藏) ----------

#[tauri::command]
pub async fn add_todo(
    store: State<'_, Store>,
    title: String,
    description: Option<String>,
) -> Result<Todo, String> {
    let title = title.trim().to_string();
    if title.is_empty() {
        return Err("标题不能为空".into());
    }
    let todo = Todo::new(title, description.unwrap_or_default());
    let t = todo.clone();
    let created = store.mutate(move |d| {
        // 新待办插到今天分组的最顶部
        let mut t = t;
        t.order = order_top_of(d, &t.sort_day);
        d.todos.push(t.clone());
        Ok(t)
    })?;
    Ok(created)
}

#[tauri::command]
pub async fn update_todo(
    store: State<'_, Store>,
    id: String,
    title: Option<String>,
    description: Option<String>,
) -> Result<Todo, String> {
    let id2 = id.clone();
    store.mutate(move |d| {
        let t = find_todo_mut(d, &id2)?;
        if let Some(title) = title {
            let title = title.trim().to_string();
            if title.is_empty() {
                return Err("标题不能为空".into());
            }
            if t.title != title {
                t.title = title;
                t.touch();
            }
        }
        if let Some(description) = description {
            if t.description != description {
                t.description = description;
                t.touch();
            }
        }
        Ok(t.clone())
    })
}

#[tauri::command]
pub async fn set_checked(store: State<'_, Store>, id: String, checked: bool) -> Result<Todo, String> {
    let id2 = id.clone();
    store.mutate(move |d| {
        let t = find_todo_mut(d, &id2)?;
        t.checked = checked;
        t.checked_at = if checked { Some(now()) } else { None };
        Ok(t.clone())
    })
}

/// 待办不可删除,只能隐藏 / 取消隐藏
#[tauri::command]
pub async fn set_hidden(store: State<'_, Store>, id: String, hidden: bool) -> Result<Todo, String> {
    let id2 = id.clone();
    store.mutate(move |d| {
        let t = find_todo_mut(d, &id2)?;
        t.hidden = hidden;
        Ok(t.clone())
    })
}

/// 拖动排序:设定分组天与组内 order(与勾选/隐藏无关,不更新编辑时间)
#[tauri::command]
pub async fn reorder_todo(
    store: State<'_, Store>,
    id: String,
    sort_day: String,
    order: f64,
) -> Result<Todo, String> {
    if !valid_day(&sort_day) {
        return Err(format!("非法的日期分组: {sort_day}(应为 YYYY-MM-DD)"));
    }
    if !order.is_finite() {
        return Err("非法的排序值".into());
    }
    let id2 = id.clone();
    store.mutate(move |d| {
        let t = find_todo_mut(d, &id2)?;
        t.sort_day = sort_day;
        t.order = order;
        Ok(t.clone())
    })
}

// ---------- 提醒 ----------

#[tauri::command]
pub async fn add_reminder(
    store: State<'_, Store>,
    id: String,
    time: String,
) -> Result<Todo, String> {
    let t = parse_time(&time)?;
    let reminder = Reminder {
        id: Uuid::now_v7().to_string(),
        time: t,
        fired_at: None,
        pinned: false,
        pinned_at: None,
    };
    let id2 = id.clone();
    let reminder2 = reminder.clone();
    store.mutate(move |d| {
        let todo = find_todo_mut(d, &id2)?;
        todo.reminders.push(reminder2);
        todo.touch();
        Ok(todo.clone())
    })
}

#[tauri::command]
pub async fn remove_reminder(
    store: State<'_, Store>,
    id: String,
    reminder_id: String,
) -> Result<Todo, String> {
    let id2 = id.clone();
    store.mutate(move |d| {
        let todo = find_todo_mut(d, &id2)?;
        let Some(pos) = todo.reminders.iter().position(|r| r.id == reminder_id) else {
            return Err(format!("未找到提醒: {reminder_id}"));
        };
        if todo.reminders[pos].fired_at.is_some() {
            return Err("已触发的提醒不能移除,请改用「关闭置顶」".into());
        }
        todo.reminders.remove(pos);
        todo.touch();
        Ok(todo.clone())
    })
}

/// 关闭置顶提醒(保留触发历史);reminder_id 为空时关闭该待办的全部置顶
#[tauri::command]
pub async fn dismiss_pin(
    store: State<'_, Store>,
    id: String,
    reminder_id: Option<String>,
) -> Result<Todo, String> {
    let id2 = id.clone();
    store.mutate(move |d| {
        let todo = find_todo_mut(d, &id2)?;
        for r in todo.reminders.iter_mut() {
            if r.pinned && reminder_id.as_deref().map_or(true, |rid| rid == r.id) {
                r.pinned = false;
                r.pinned_at = None;
            }
        }
        Ok(todo.clone())
    })
}

// ---------- 特殊操作 ----------

#[tauri::command]
pub async fn add_action(
    store: State<'_, Store>,
    id: String,
    kind: ActionKind,
    value: String,
) -> Result<Todo, String> {
    let value = value.trim().to_string();
    if value.is_empty() {
        return Err("操作目标不能为空".into());
    }
    let action = SpecialAction { id: Uuid::now_v7().to_string(), kind, value };
    let id2 = id.clone();
    let action2 = action.clone();
    store.mutate(move |d| {
        let todo = find_todo_mut(d, &id2)?;
        todo.actions.push(action2);
        todo.touch();
        Ok(todo.clone())
    })
}

/// 通过系统选择器选一个文件夹/文件,并作为操作添加到待办。
/// openFile 用文件选择器,openFolder/openTerminal 用文件夹选择器;
/// async 命令跑在工作线程,blocking 选择器不会死锁主线程。
#[tauri::command]
pub async fn pick_path_action(
    app: AppHandle,
    store: State<'_, Store>,
    todo_id: String,
    kind: ActionKind,
) -> Result<Option<Todo>, String> {
    let picked = match kind {
        ActionKind::OpenFile => app.dialog().file().blocking_pick_file(),
        _ => app.dialog().file().blocking_pick_folder(),
    };
    let Some(path) = picked else { return Ok(None) };
    let path = path.into_path().map_err(|e| format!("路径无效: {e}"))?;
    let action = SpecialAction {
        id: Uuid::now_v7().to_string(),
        kind,
        value: path.display().to_string(),
    };
    let todo_id2 = todo_id.clone();
    let action2 = action.clone();
    let out = store.mutate(move |d| {
        let todo = find_todo_mut(d, &todo_id2)?;
        todo.actions.push(action2);
        todo.touch();
        Ok(todo.clone())
    })?;
    Ok(Some(out))
}

#[tauri::command]
pub async fn remove_action(
    store: State<'_, Store>,
    id: String,
    action_id: String,
) -> Result<Todo, String> {
    let id2 = id.clone();
    store.mutate(move |d| {
        let todo = find_todo_mut(d, &id2)?;
        let Some(pos) = todo.actions.iter().position(|a| a.id == action_id) else {
            return Err(format!("未找到操作: {action_id}"));
        };
        todo.actions.remove(pos);
        todo.touch();
        Ok(todo.clone())
    })
}

#[tauri::command]
pub async fn run_action(app: AppHandle, store: State<'_, Store>, id: String, action_id: String) -> Result<(), String> {
    let (action, terminal) = {
        let data = store.read()?;
        let todo = data
            .todos
            .iter()
            .find(|t| t.id == id)
            .ok_or_else(|| format!("未找到待办: {id}"))?;
        let action = todo
            .actions
            .iter()
            .find(|a| a.id == action_id)
            .cloned()
            .ok_or_else(|| format!("未找到操作: {action_id}"))?;
        (action, data.settings.terminal.clone())
    };
    match action.kind {
        ActionKind::OpenFolder | ActionKind::OpenFile => app
            .opener()
            .open_path(&action.value, None::<&str>)
            .map_err(|e| format!("打开失败: {e}")),
        ActionKind::OpenLink => app
            .opener()
            .open_url(&action.value, None::<&str>)
            .map_err(|e| format!("打开链接失败: {e}")),
        ActionKind::OpenTerminal => open_terminal(&action.value, &terminal),
    }
}

/// 在指定目录打开终端。terminal 取值见 store::TERMINAL_CHOICES:
/// auto = Windows 优先 Windows Terminal 缺省回退 cmd,macOS 用 Terminal.app;
/// wt / cmd / powershell 仅 Windows 生效,其他平台回落 auto
fn open_terminal(dir: &str, terminal: &str) -> Result<(), String> {
    if !std::path::Path::new(dir).is_dir() {
        return Err(format!("目录不存在: {dir}"));
    }
    terminal_impl(dir, terminal)
}

#[cfg(target_os = "windows")]
fn terminal_impl(dir: &str, terminal: &str) -> Result<(), String> {
    use std::process::Command;
    let has_wt = Command::new("where")
        .arg("wt")
        .output()
        .map(|o| o.status.success())
        .unwrap_or(false);
    let choice = match terminal {
        "wt" if !has_wt => {
            return Err("未找到 Windows Terminal(wt.exe),请安装它或在设置中改用其他终端".into());
        }
        "wt" => "wt",
        "cmd" => "cmd",
        "powershell" => "powershell",
        // auto 与未知值:有 wt 用 wt,否则 cmd
        _ if has_wt => "wt",
        _ => "cmd",
    };
    let r = match choice {
        "wt" => Command::new("cmd")
            .args(["/C", "start", "Todo2", "wt", "-d", dir])
            .spawn(),
        "powershell" => Command::new("cmd")
            .args([
                "/C",
                "start",
                "Todo2",
                "powershell",
                "-NoExit",
                "-Command",
                &format!("Set-Location -LiteralPath '{}'", dir.replace('\'', "''")),
            ])
            .spawn(),
        _ => Command::new("cmd")
            .args(["/C", "start", "Todo2", "cmd", "/K", &format!("cd /d {dir}")])
            .spawn(),
    };
    r.map(|_| ()).map_err(|e| format!("打开终端失败: {e}"))
}

#[cfg(target_os = "macos")]
fn terminal_impl(dir: &str, _terminal: &str) -> Result<(), String> {
    std::process::Command::new("open")
        .args(["-a", "Terminal", dir])
        .spawn()
        .map(|_| ())
        .map_err(|e| format!("打开终端失败: {e}"))
}

#[cfg(target_os = "linux")]
fn terminal_impl(dir: &str, _terminal: &str) -> Result<(), String> {
    for term in ["x-terminal-emulator", "gnome-terminal", "konsole", "xterm"] {
        let r = std::process::Command::new(term)
            .arg("--working-directory")
            .arg(dir)
            .spawn();
        if r.is_ok() {
            return Ok(());
        }
    }
    Err("未找到可用的终端程序".into())
}

// ---------- 图片 ----------

fn import_image_from_path(store: &Store, todo_id: &str, src: PathBuf) -> Result<TodoImage, String> {
    if !src.is_file() {
        return Err(format!("文件不存在: {}", src.display()));
    }
    let ext = src
        .extension()
        .and_then(|e| e.to_str())
        .map(|e| e.to_ascii_lowercase())
        .unwrap_or_else(|| "png".into());
    let file = format!("{}.{}", Uuid::now_v7(), ext);
    let dest = store.images_dir().join(&file);
    std::fs::copy(&src, &dest).map_err(|e| format!("复制图片失败: {e}"))?;
    let image = TodoImage { id: Uuid::now_v7().to_string(), file, added_at: now() };
    let image2 = image.clone();
    let todo_id = todo_id.to_string();
    store.mutate(move |d| {
        let todo = find_todo_mut(d, &todo_id)?;
        todo.images.push(image2);
        todo.touch();
        Ok(todo.clone())
    })?;
    Ok(image)
}

/// 弹出文件选择器并导入
#[tauri::command]
pub async fn pick_image(
    app: AppHandle,
    store: State<'_, Store>,
    todo_id: String,
) -> Result<Option<TodoImage>, String> {
    let picked = app
        .dialog()
        .file()
        .add_filter("图片", &["png", "jpg", "jpeg", "gif", "webp", "bmp"])
        .blocking_pick_file();
    let Some(path) = picked else { return Ok(None) };
    let path = path
        .into_path()
        .map_err(|e| format!("路径无效: {e}"))?;
    Ok(Some(import_image_from_path(&store, &todo_id, path)?))
}

/// 读取剪贴板图片并导入
#[tauri::command]
pub async fn paste_image(store: State<'_, Store>, todo_id: String) -> Result<Option<TodoImage>, String> {
    let mut clipboard =
        arboard::Clipboard::new().map_err(|e| format!("无法访问剪贴板: {e}"))?;
    let img = clipboard
        .get_image()
        .map_err(|e| format!("剪贴板中没有图片: {e}"))?;
    let rgba = img.bytes.into_owned();
    let mut png = Vec::new();
    {
        let canvas = image::RgbaImage::from_raw(img.width as u32, img.height as u32, rgba)
            .ok_or("剪贴板图片数据无效")?;
        image::DynamicImage::ImageRgba8(canvas)
            .write_to(&mut Cursor::new(&mut png), image::ImageFormat::Png)
            .map_err(|e| format!("编码图片失败: {e}"))?;
    }
    let file = format!("{}.png", Uuid::now_v7());
    std::fs::write(store.images_dir().join(&file), &png)
        .map_err(|e| format!("保存图片失败: {e}"))?;
    let image = TodoImage { id: Uuid::now_v7().to_string(), file, added_at: now() };
    let image2 = image.clone();
    let todo_id2 = todo_id.clone();
    store.mutate(move |d| {
        let todo = find_todo_mut(d, &todo_id2)?;
        todo.images.push(image2);
        todo.touch();
        Ok(todo.clone())
    })?;
    Ok(Some(image))
}

/// 返回 data URL,前端直接 <img src> 展示
#[tauri::command]
pub async fn get_image_data(store: State<'_, Store>, file: String) -> Result<String, String> {
    let path = store.image_path(&file)?;
    let bytes = std::fs::read(&path).map_err(|e| format!("读取图片失败: {e}"))?;
    let mime = match path
        .extension()
        .and_then(|e| e.to_str())
        .map(|e| e.to_ascii_lowercase())
        .as_deref()
    {
        Some("jpg") | Some("jpeg") => "image/jpeg",
        Some("gif") => "image/gif",
        Some("webp") => "image/webp",
        Some("bmp") => "image/bmp",
        _ => "image/png",
    };
    Ok(format!("data:{mime};base64,{}", B64.encode(bytes)))
}

// ---------- 设置 ----------

#[tauri::command]
pub async fn update_settings(
    app: AppHandle,
    store: State<'_, Store>,
    close_to_tray: Option<bool>,
    autostart: Option<bool>,
    theme: Option<String>,
    terminal: Option<String>,
) -> Result<Settings, String> {
    let settings = store.mutate(|d| {
        if let Some(v) = close_to_tray {
            d.settings.close_to_tray = v;
        }
        if let Some(v) = autostart {
            d.settings.autostart = v;
        }
        if let Some(v) = theme {
            if v != "light" && v != "dark" {
                return Err(format!("未知主题: {v}"));
            }
            d.settings.theme = v;
        }
        if let Some(v) = terminal {
            if !TERMINAL_CHOICES.contains(&v.as_str()) {
                return Err(format!(
                    "未知终端: {v}(支持 {})",
                    TERMINAL_CHOICES.join("/")
                ));
            }
            d.settings.terminal = v;
        }
        Ok(d.settings.clone())
    })?;
    if let Some(v) = autostart {
        let autolaunch = app.autolaunch();
        if v {
            autolaunch.enable().map_err(|e| format!("设置开机自启失败: {e}"))?;
        } else {
            autolaunch.disable().map_err(|e| format!("关闭开机自启失败: {e}"))?;
        }
    }
    Ok(settings)
}
