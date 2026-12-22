//! 数据文件监听:MCP 进程(或手工编辑)修改 todos.json 后,
//! GUI 在防抖 200ms 后重新加载并向前端广播 store-changed 事件。

use std::sync::mpsc;
use std::time::Duration;

use notify::{RecursiveMode, Watcher};
use tauri::{Emitter, Manager};

use crate::store::Store;

pub fn start(app: tauri::AppHandle) {
    std::thread::spawn(move || {
        let store = app.state::<Store>().inner().clone();
        let (tx, rx) = mpsc::channel::<()>();
        let mut watcher = match notify::recommended_watcher(move |_res| {
            let _ = tx.send(());
        }) {
            Ok(w) => w,
            Err(_) => return,
        };
        if watcher.watch(store.dir(), RecursiveMode::NonRecursive).is_err() {
            return;
        }
        loop {
            if rx.recv().is_err() {
                return;
            }
            // 防抖:等待写入静默
            while rx.recv_timeout(Duration::from_millis(200)).is_ok() {}
            // 自己进程的写入也会触发监听,读取到的必然是最新数据,直接广播
            if let Ok(data) = store.read() {
                if let Ok(json) = serde_json::to_value(&data) {
                    let _ = app.emit("store-changed", json);
                }
            }
        }
    });
}
