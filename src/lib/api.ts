import { invoke } from "@tauri-apps/api/core";
import type { ActionKind, AppData, Settings, Todo, TodoImage } from "./types";

export const api = {
  listAll: () => invoke<AppData>("list_all"),
  getMeta: () => invoke<{ dataDir: string; version: string }>("get_meta"),

  addTodo: (title: string) => invoke<Todo>("add_todo", { title }),
  updateTodo: (id: string, patch: { title?: string; description?: string }) =>
    invoke<Todo>("update_todo", { id, ...patch }),
  setChecked: (id: string, checked: boolean) => invoke<Todo>("set_checked", { id, checked }),
  setHidden: (id: string, hidden: boolean) => invoke<Todo>("set_hidden", { id, hidden }),
  reorderTodo: (id: string, sortDay: string, order: number) =>
    invoke<Todo>("reorder_todo", { id, sortDay, order }),

  addReminder: (id: string, time: string) => invoke<Todo>("add_reminder", { id, time }),
  removeReminder: (id: string, reminderId: string) =>
    invoke<Todo>("remove_reminder", { id, reminderId }),
  dismissPin: (id: string, reminderId?: string) =>
    invoke<Todo>("dismiss_pin", { id, reminderId }),

  addAction: (id: string, kind: ActionKind, value: string) =>
    invoke<Todo>("add_action", { id, kind, value }),
  pickPathAction: (todoId: string, kind: ActionKind) =>
    invoke<Todo | null>("pick_path_action", { todoId, kind }),
  removeAction: (id: string, actionId: string) =>
    invoke<Todo>("remove_action", { id, actionId }),
  runAction: (id: string, actionId: string) => invoke<void>("run_action", { id, actionId }),

  pickImage: (todoId: string) => invoke<TodoImage | null>("pick_image", { todoId }),
  pasteImage: (todoId: string) => invoke<TodoImage | null>("paste_image", { todoId }),
  getImageData: (file: string) => invoke<string>("get_image_data", { file }),

  updateSettings: (patch: {
    closeToTray?: boolean;
    autostart?: boolean;
    theme?: string;
    terminal?: string;
  }) => invoke<Settings>("update_settings", patch),
};
