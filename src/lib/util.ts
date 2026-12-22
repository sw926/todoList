export function fmtTime(iso: string | null | undefined): string {
  if (!iso) return "";
  const d = new Date(iso);
  if (Number.isNaN(d.getTime())) return iso;
  return d.toLocaleString("zh-CN", {
    year: "numeric",
    month: "2-digit",
    day: "2-digit",
    hour: "2-digit",
    minute: "2-digit",
  });
}

/** datetime-local 输入框格式: YYYY-MM-DDTHH:mm */
export function toLocalInputValue(d: Date): string {
  const pad = (n: number) => String(n).padStart(2, "0");
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}T${pad(d.getHours())}:${pad(d.getMinutes())}`;
}

/** 分割线标签:今天 / 昨天 / 前天 / M月d日 周X(跨年加年份) */
export function dayLabel(day: string): string {
  const [y, m, d] = day.split("-").map(Number);
  if (!y || !m || !d) return day;
  const date = new Date(y, m - 1, d);
  const now = new Date();
  const today0 = new Date(now.getFullYear(), now.getMonth(), now.getDate());
  const diff = Math.round((today0.getTime() - date.getTime()) / 86400000);
  if (diff === 0) return "今天";
  if (diff === 1) return "昨天";
  if (diff === 2) return "前天";
  const base = `${m}月${d}日`;
  if (y !== now.getFullYear()) return `${y}年${base}`;
  const weekday = ["周日", "周一", "周二", "周三", "周四", "周五", "周六"][date.getDay()];
  return `${base} ${weekday}`;
}

export const kindLabels: Record<string, string> = {
  openFolder: "打开文件夹",
  openFile: "打开文件",
  openTerminal: "在终端打开",
  openLink: "打开链接",
};

export const kindIcons: Record<string, string> = {
  openFolder: "📁",
  openFile: "📄",
  openTerminal: "💻",
  openLink: "🔗",
};
