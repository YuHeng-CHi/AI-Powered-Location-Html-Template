/* ============================================================
   data.js · 数据集生成器
   - 名单与最新一场（2026-11-27 线代早八）为真实接龙数据
   - 历史场次为确定性种子生成的演示数据（Build_Skills 可整体替换）
   ============================================================ */

"use strict";

// mulberry32 种子随机数发生器 —— 种子固定则序列固定
function mulberry32(seed) {
  return function () {
    seed |= 0;
    seed = (seed + 0x6d2b79f5) | 0;
    let t = Math.imul(seed ^ (seed >>> 15), 1 | seed);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

// ---- 真实名单（28 人，来自线代早八到场接龙） ----
const ROSTER_NAMES = [
  "吴逸江", "杨铠瑜", "孙政语", "费庄裕", "傅阳", "廖怡然", "陈康熙",
  "唐于皓", "吕鸿睿", "孙琳雅", "何梓祺", "张梓莹", "齐桓", "谷佳悦",
  "卢承琦", "路阳", "江昱", "孟子祺", "段宇涵", "迟钰恒", "孙畅",
  "张家侨", "王宇轩", "刘晗培", "郭滨榕", "方一哲", "张璨", "李冠葶",
];

const COURSES = ["线性代数", "数据结构", "操作系统", "英语精读", "体育"];

// ---- 座位解析（col: 0左 / 1中左 / 2中右 / 3右；row: 1=最前排 → 6=最后排） ----
// 解析规则：倒数第N排 = 7-N；中间未指明左右时分配到相邻中列；"最后两排"取倒数第二排
const LATEST_SEATS = [
  { name: "孙政语", col: 3, row: 1 },
  { name: "傅阳", col: 3, row: 1 },
  { name: "廖怡然", col: 1, row: 1 },
  { name: "吴逸江", col: 3, row: 2 },
  { name: "吕鸿睿", col: 1, row: 3 },
  { name: "路阳", col: 1, row: 3 },
  { name: "费庄裕", col: 0, row: 4 },
  { name: "王宇轩", col: 0, row: 4 },
  { name: "卢承琦", col: 1, row: 4 },
  { name: "何梓祺", col: 2, row: 4 },
  { name: "谷佳悦", col: 2, row: 4 },
  { name: "杨铠瑜", col: 3, row: 4 },
  { name: "孙琳雅", col: 3, row: 4 },
  { name: "段宇涵", col: 0, row: 5 },
  { name: "迟钰恒", col: 0, row: 5 },
  { name: "刘晗培", col: 0, row: 5 },
  { name: "陈康熙", col: 1, row: 5 },
  { name: "方一哲", col: 1, row: 5 },
  { name: "江昱", col: 2, row: 5, note: "约位" },
  { name: "张家侨", col: 0, row: 6 },
  { name: "张梓莹", col: 1, row: 6 },
  { name: "孟子祺", col: 2, row: 6 },
  { name: "唐于皓", col: 3, row: 6 },
  { name: "孙畅", col: 3, row: 6 },
  { name: "郭滨榕", col: 3, row: 6, note: "靠门" },
];

const LEAVE_NAMES = ["齐桓", "张璨", "李冠葶"];

// 最新一场：2026-11-27 线性代数 早八接龙
const LATEST_SESSION = {
  date: "11/27",
  weekday: 4,
  course: "线性代数",
  total: 28,
  present: 25,
  late: 0,
  early: 0,
  absent: 0,
  leave: 3,
  rate: +(25 / 28 * 100).toFixed(1),
  avgTime: "07:52",
  realtime: true,
};

/**
 * 生成演示数据。
 * @param {number} seed 随机种子（改变它即可“随机生成演示数据”）
 */
function generateDataset(seed) {
  const rnd = mulberry32(seed);
  const TOTAL = ROSTER_NAMES.length;

  // ---- 场次：2026-10-19 起每工作日一场，共 29 场演示 + 1 场真实接龙 ----
  const sessions = [];
  const start = new Date(2026, 9, 19); // 2026-10-19 周一
  let drift = 0.84 + rnd() * 0.06;

  let d = new Date(start);
  while (sessions.length < 29) {
    const day = d.getDay();
    if (day >= 1 && day <= 5) {
      // 跳过 11/27，由真实数据接管
      if (d.getMonth() === 10 && d.getDate() === 27) {
        d.setDate(d.getDate() + 1);
        continue;
      }
      drift += (rnd() - 0.5) * 0.06;
      drift = Math.min(0.97, Math.max(0.66, drift));
      const present = Math.round(TOTAL * drift);
      const absent = Math.round((TOTAL - present) * (0.45 + rnd() * 0.3));
      const late = Math.round((TOTAL - present - absent) * (0.55 + rnd() * 0.3));
      const early = TOTAL - present - absent - late;
      const minute = Math.floor(45 + rnd() * 12);
      sessions.push({
        date: `${d.getMonth() + 1}/${d.getDate()}`,
        weekday: day - 1,
        course: COURSES[Math.floor(rnd() * COURSES.length)],
        total: TOTAL,
        present,
        late,
        early,
        absent,
        leave: 0,
        rate: +(present / TOTAL * 100).toFixed(1),
        avgTime: `07:${minute}`,
      });
    }
    d.setDate(d.getDate() + 1);
  }
  sessions.push({ ...LATEST_SESSION });

  // ---- 学生：出勤表现正态分布 + 少数“重点观察对象” ----
  const students = ROSTER_NAMES.map((name, i) => {
    const r = rnd();
    let rate;
    if (i === 6 || i === 18) rate = 0.52 + rnd() * 0.1; // 出勤率偏低（演示用的预警对象）
    else if (i === 12 || i === 23) rate = 0.74 + rnd() * 0.08; // 出勤率略低 + 迟到偏多（演示对象）
    else rate = 0.86 + r * 0.14;
    rate = Math.min(1, rate);

    const checkins = Math.min(sessions.length, Math.round(rate * sessions.length));
    const lateCount = Math.min(
      checkins,
      i === 12 || i === 23
        ? Math.round(checkins * 0.35)
        : Math.round(checkins * rnd() * 0.12)
    );
    // 合理性约束：连续签到不能超过签到总次数
    const streak = Math.min(
      checkins,
      rate > 0.9
        ? Math.round(sessions.length * (0.5 + rnd() * 0.5))
        : Math.round(sessions.length * rnd() * 0.3)
    );

    let status = "ok";
    if (rate < 0.65) status = "bad";
    else if (rate < 0.82 || lateCount > 5) status = "warn";

    return {
      id: `S${String(2026101 + i)}`,
      name,
      checkins,
      late: lateCount,
      rate: +(rate * 100).toFixed(1),
      streak,
      status,
      onLeave: LEAVE_NAMES.includes(name),
    };
  });

  return {
    meta: {
      className: "早八线代班",
      teacher: "王老师",
      period: `${sessions[0].date} ~ ${sessions[sessions.length - 1].date}`,
      totalSessions: sessions.length,
      totalStudents: TOTAL,
      generatedAt: "2026-11-27",
    },
    sessions,
    students,
    latest: {
      session: LATEST_SESSION,
      seats: LATEST_SEATS,
      leaveNames: LEAVE_NAMES,
      rows: 6,
      cols: ["左侧", "中左", "中右", "右侧"],
      timeLabel: "早八 · 08:00 接龙",
    },
  };
}
