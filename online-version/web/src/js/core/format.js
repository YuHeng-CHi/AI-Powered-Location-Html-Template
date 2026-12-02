// ============================================================
// core/format.js · 展示层格式化（ES Module）
// 状态标签、时间、数字统一在这里，避免前后端各自一套文案。
// ============================================================

/** 考勤状态 → 中文标签（与后端状态码一一对应） */
export const STATUS_LABELS = {
  present: "已到",
  leave: "请假",
  special: "特殊情况",
  absent: "缺勤",
  // 历史数据里可能存在的旧状态，仅用于显示
  late: "迟到",
  early: "早退",
};

/** 状态下拉可选值（只有四种） */
export const STATUS_OPTIONS = ["present", "leave", "special", "absent"];

export function statusLabel(status) {
  return STATUS_LABELS[status] || status || "";
}

/** ISO 时间 → YYYY-MM-DD HH:mm */
export function formatDateTime(iso) {
  if (!iso) return "";
  const text = String(iso).replace("T", " ");
  return text.length >= 16 ? text.slice(0, 16) : text;
}

/** 0-100 百分比，保留一位小数 */
export function formatPercent(value) {
  const number = Number(value);
  return Number.isFinite(number) ? number.toFixed(1) + "%" : "—";
}
