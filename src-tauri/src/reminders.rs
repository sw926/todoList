//! 提醒调度器:驻留 GUI 进程的 tokio 任务。
//!
//! 策略:每次醒来扫描一次到期提醒(发送系统通知 + 置顶),
//! 然后睡到「最近一次到期时间」与 60 秒中较小的一个 —— 无常驻轮询空转,
//! 60 秒上限是为了能及时感知 MCP 进程新增的提醒。启动时的第一次醒来
//! 会补发应用关闭期间过期的提醒。

use std::time::Duration;

use chrono::{Local, TimeDelta};
use tauri::{Emitter, Manager};
use tauri_plugin_notification::NotificationExt;

use crate::store::{fmt_time, Store};

struct DueItem {
    todo_id: String,
    todo_title: String,
    reminder_id: String,
    time: chrono::DateTime<Local>,
}

fn collect_due(store: &Store, now: chrono::DateTime<Local>) -> Vec<DueItem> {
    let Ok(data) = store.read() else { return vec![] };
    let mut due = vec![];
    for t in &data.todos {
        for r in &t.reminders {
            if r.fired_at.is_none() && r.time <= now {
                due.push(DueItem {
                    todo_id: t.id.clone(),
                    todo_title: t.title.clone(),
                    reminder_id: r.id.clone(),
                    time: r.time,
                });
            }
        }
    }
    due.sort_by(|a, b| a.time.cmp(&b.time));
    due
}

fn next_due(store: &Store) -> Option<chrono::DateTime<Local>> {
    let data = store.read().ok()?;
    data.todos
        .iter()
        .flat_map(|t| t.reminders.iter())
        .filter(|r| r.fired_at.is_none())
        .map(|r| r.time)
        .min()
}

pub fn start(app: tauri::AppHandle) {
    tauri::async_runtime::spawn(async move {
        let store = app.state::<Store>().inner().clone();
        loop {
            let now = Local::now();
            let due = collect_due(&store, now);
            if !due.is_empty() {
                let marks: Vec<(String, String)> = due
                    .iter()
                    .map(|d| (d.todo_id.clone(), d.reminder_id.clone()))
                    .collect();
                let _ = store.mutate(move |d| {
                    for (todo_id, reminder_id) in &marks {
                        if let Some(t) = d.todos.iter_mut().find(|t| &t.id == todo_id) {
                            if let Some(r) =
                                t.reminders.iter_mut().find(|r| &r.id == reminder_id)
                            {
                                if r.fired_at.is_none() {
                                    r.fired_at = Some(now);
                                    r.pinned = true;
                                    r.pinned_at = Some(now);
                                }
                            }
                        }
                    }
                    Ok(())
                });
                for d in &due {
                    let _ = app
                        .notification()
                        .builder()
                        .title(format!("⏰ {}", d.todo_title))
                        .body(format!("提醒时间已到({})", fmt_time(&d.time)))
                        .show();
                }
                // 立即把变更推给前端(不等文件监听)
                if let Ok(data) = store.read() {
                    if let Ok(json) = serde_json::to_value(&data) {
                        let _ = app.emit("store-changed", json);
                    }
                }
            }

            let next = next_due(&store);
            let until = next.map(|t| t - Local::now()).unwrap_or(TimeDelta::seconds(60));
            let ms = until.num_milliseconds().clamp(1000, 60_000) as u64;
            tokio::time::sleep(Duration::from_millis(ms)).await;
        }
    });
}
