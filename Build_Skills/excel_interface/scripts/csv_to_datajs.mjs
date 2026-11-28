#!/usr/bin/env node
/* ============================================================
   csv_to_datajs.mjs · CSV → src/js/custom_data.js（零依赖）
   用法：
     node csv_to_datajs.mjs <输入.csv> [--class 班级名] [--teacher 教师] [--out 输出路径]
   校验失败时拒绝生成并打印原因。
   ============================================================ */

import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const __dirname = path.dirname(fileURLToPath(import.meta.url));

function parseArgs(argv) {
  const args = { out: null, cls: "未命名班级", teacher: "未填写" };
  const pos = [];
  for (let i = 0; i < argv.length; i++) {
    if (argv[i] === "--class") args.cls = argv[++i];
    else if (argv[i] === "--teacher") args.teacher = argv[++i];
    else if (argv[i] === "--out") args.out = argv[++i];
    else pos.push(argv[i]);
  }
  args.input = pos[0];
  return args;
}

function fail(errors) {
  console.error("✗ 校验未通过，已拒绝生成：");
  errors.forEach((e) => console.error("  - " + e));
  process.exit(1);
}

function main() {
  const args = parseArgs(process.argv.slice(2));
  if (!args.input) {
    console.error("用法：node csv_to_datajs.mjs <输入.csv> [--class 班级名] [--teacher 教师] [--out 输出路径]");
    process.exit(1);
  }
  const raw = fs.readFileSync(args.input, "utf-8").replace(/^\uFEFF/, "");
  const lines = raw.split(/\r?\n/).filter((l) => l.trim());

  // ---- 分段 ----
  const sIdx = lines.findIndex((l) => l.startsWith("日期"));
  const uIdx = lines.findIndex((l) => l.startsWith("学号"));
  if (sIdx < 0) fail(["找不到场次表头（日期,课程,应到,…）"]);
  if (uIdx < 0) fail(["找不到学生表头（学号,姓名,…）"]);

  const errors = [];
  const warnings = [];

  // ---- 场次 ----
  const sessions = [];
  const seenDates = new Set();
  for (let i = sIdx + 1; i < uIdx; i++) {
    const cols = lines[i].split(",").map((c) => c.trim());
    if (cols.length < 4 || !cols[0]) continue;
    const [date, course, total, present, late, early, absent, leave] = cols;
    const t = +total, p = +present;
    const lt = +late || 0, er = +early || 0, ab = +absent || 0, lv = +leave || 0;
    if (!t || t <= 0 || !Number.isInteger(t)) { errors.push(`第 ${i + 1} 行：应到人数「${total}」不是正整数`); continue; }
    if (Number.isNaN(p)) { errors.push(`第 ${i + 1} 行：实到人数「${present}」不是数字`); continue; }
    if (p > t) errors.push(`第 ${i + 1} 行（${date}）：实到 ${p} 人超过应到 ${t} 人`);
    // 加和必须严格等于应到（迟到/早退/缺勤/请假都是"未正常到场"的细分，不能互相矛盾）
    if (p + lt + er + ab + lv !== t) errors.push(`第 ${i + 1} 行（${date}）：实到+迟到+早退+缺勤+请假=${p + lt + er + ab + lv}，不等于应到 ${t}（差 ${t - (p + lt + er + ab + lv)} 人）`);
    if ([lt, er, ab, lv].some((v) => v < 0 || !Number.isInteger(v))) errors.push(`第 ${i + 1} 行（${date}）：存在负数或非整数人数`);
    if (seenDates.has(date + course)) warnings.push(`第 ${i + 1} 行：「${date} ${course}」与之前场次重复`);
    seenDates.add(date + course);
    sessions.push({
      date, course, total: t, present: p,
      late: lt, early: er, absent: ab, leave: lv,
      rate: +(p / t * 100).toFixed(1),
      // 注意：CSV 不含"星期/平均到课时间"，页面也不消费这两个字段，
      // 因此不再伪造 weekday / avgTime，避免假数据流入下游。
    });
  }
  if (!sessions.length) errors.push("场次段没有任何有效数据行");

  // ---- 学生 ----
  const students = [];
  for (let i = uIdx + 1; i < lines.length; i++) {
    const cols = lines[i].split(",").map((c) => c.trim());
    if (cols.length < 2 || !cols[1]) continue;
    const [id, name, checkins, late, rate, streak, status] = cols;
    const ck = +checkins, lt = +late || 0, st = +streak || 0;
    if (Number.isNaN(ck)) { errors.push(`第 ${i + 1} 行（${name}）：签到次数「${checkins}」不是数字`); continue; }
    if (ck > sessions.length) errors.push(`第 ${i + 1} 行（${name}）：签到 ${ck} 次，但总场次只有 ${sessions.length} 次`);
    if (st > ck) errors.push(`第 ${i + 1} 行（${name}）：最长连续 ${st} 次超过签到总次数 ${ck} 次`);
    const stt = ["ok", "warn", "bad"].includes((status || "").trim()) ? status.trim() : "ok";
    students.push({
      id: id || `S${String(100 + students.length)}`,
      name,
      checkins: ck,
      late: lt,
      rate: sessions.length ? +(ck / sessions.length * 100).toFixed(1) : 0,
      streak: st,
      status: stt,
      onLeave: false,
    });
  }
  if (!students.length) errors.push("学生段没有任何有效数据行");

  if (errors.length) fail(errors);
  warnings.forEach((w) => console.warn("! " + w));

  const dataset = {
    meta: {
      className: args.cls,
      teacher: args.teacher,
      period: `${sessions[0].date} ~ ${sessions[sessions.length - 1].date}`,
      totalSessions: sessions.length,
      totalStudents: students.length,
      generatedAt: new Date().toISOString().slice(0, 10),
    },
    sessions,
    students,
  };

  const out =
    args.out ||
    path.join(__dirname, "..", "..", "..", "src", "js", "custom_data.js");
  const banner =
    "/* 由 Build_Skills/excel_interface 生成 · " + new Date().toISOString() + "\n" +
    "   本文件含真实数据时请勿提交到公开仓库。\n" +
    "   要恢复演示数据：清空本文件（只保留注释）或删除本文件 */\n";
  fs.writeFileSync(out, banner + "const CUSTOM_DATA = " + JSON.stringify(dataset, null, 2) + ";\n", "utf-8");
  console.log(`✓ 已生成 ${out}`);
  console.log(`  场次 ${sessions.length} 条 · 学生 ${students.length} 名`);
}

main();
