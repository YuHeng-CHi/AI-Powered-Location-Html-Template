/* ============================================================
   data.js · 空模板数据集（可发布版）
   - 不内置任何名单与场次，开箱即为空状态
   - 数据由 Build_Skills（collect_data / excel_interface）写入
     custom_data.js 后自动接管，或页面内“导入场次 CSV”
   ============================================================ */

"use strict";

/**
 * 生成空数据集。seed 保留接口兼容（占位，无演示数据）。
 * 数据结构契约（Build-AI 填充时保持同构）：
 *   meta:     { className, teacher, period, totalSessions, totalStudents, generatedAt }
 *   sessions: [{ date, weekday, course, total, present, late, early, absent, leave, rate, avgTime, realtime? }]
 *   students: [{ id, name, checkins, late, rate, streak, status, onLeave }]
 *   latest:   { session, seats, leaveNames, rows, cols, timeLabel } | null
 */
function generateDataset(seed) { // eslint-disable-line no-unused-vars
  return {
    meta: {
      className: "未命名班级",
      teacher: "",
      period: "—",
      totalSessions: 0,
      totalStudents: 0,
      generatedAt: "",
    },
    sessions: [],
    students: [],
    latest: null,
  };
}
