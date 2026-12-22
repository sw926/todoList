import { listen } from "@tauri-apps/api/event";
import { api } from "./api";
import type { AppData, Todo } from "./types";

class AppStore {
  data = $state<AppData>({
    todos: [],
    settings: { closeToTray: true, autostart: false, theme: "light", terminal: "auto" },
  });
  ready = $state(false);
  /** 主列表 / 已隐藏 两个视图 */
  tab = $state<"active" | "hidden">("active");
  search = $state("");
  /** 手风琴:同一时间只展开一个详情 */
  expandedId = $state<string | null>(null);
  settingsOpen = $state(false);
  viewer = $state<{ file: string } | null>(null);
  err = $state("");
  private started = false;

  async init() {
    if (this.started) return;
    this.started = true;
    try {
      this.data = await api.listAll();
    } catch (e) {
      this.err = String(e);
    }
    this.ready = true;
    // 后端广播:GUI 自身写入 / MCP 进程写入 / 提醒触发,统一在这里刷新
    await listen<AppData>("store-changed", (e) => {
      this.data = e.payload;
    });
  }

  add(todo: Todo) {
    this.data.todos.unshift(todo);
  }

  replace(todo: Todo) {
    const i = this.data.todos.findIndex((t) => t.id === todo.id);
    if (i >= 0) this.data.todos[i] = todo;
  }

  /** 定位某个待办:切到主列表、展开详情并滚动到可见 */
  locate(id: string) {
    this.tab = "active";
    this.expandedId = id;
    setTimeout(() => {
      document
        .getElementById(`todo-${id}`)
        ?.scrollIntoView({ behavior: "smooth", block: "center" });
    }, 80);
  }

  showError(e: unknown) {
    this.err = typeof e === "string" ? e : e instanceof Error ? e.message : String(e);
    setTimeout(() => (this.err = ""), 4000);
  }
}

export const store = new AppStore();
