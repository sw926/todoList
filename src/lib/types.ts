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
  /** 分组所在天 YYYY-MM-DD(跨天拖动会改变) */
  sortDay: string;
  /** 组内排序值,越小越靠前 */
  order: number;
}

export interface Settings {
  closeToTray: boolean;
  autostart: boolean;
  /** light / dark */
  theme: string;
  /** 「在终端打开」使用的终端: auto / wt / cmd / powershell */
  terminal: string;
}

export interface AppData {
  todos: Todo[];
  settings: Settings;
}
