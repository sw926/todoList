export type ActionKind = "openFolder" | "openFile" | "openTerminal" | "openLink";

export interface TodoImage {
  id: string;
  file: string;
  addedAt: string;
}

export interface SpecialAction {
  id: string;
  kind: ActionKind;
  value: string;
}

export interface Reminder {
  id: string;
  time: string;
  firedAt: string | null;
  pinned: boolean;
  pinnedAt: string | null;
}

export interface Todo {
  id: string;
  title: string;
  description: string;
  images: TodoImage[];
  actions: SpecialAction[];
  checked: boolean;
  checkedAt: string | null;
  hidden: boolean;
  createdAt: string;
  lastEditedAt: string;
  reminders: Reminder[];
}

export interface Settings {
  closeToTray: boolean;
  autostart: boolean;
}

export interface AppData {
  todos: Todo[];
  settings: Settings;
}
