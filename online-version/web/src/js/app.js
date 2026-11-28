/* ============================================================
   app.js · 页面渲染与交互（深海蓝主题 · 手机优先 · 联网版）
   数据流：OV.api.report() → DATA → renderAll(data)
           接口异常时回退 generateDataset(SEED)（本地演示兜底，页面不白屏）
   登录态：OV.api.requireAuth() 校验会话，顶栏展示当前用户；退出后回登录页
   ============================================================ */

"use strict";

let SEED = 20261127;
let DATA = null;

/* ---------------- 联网版顶栏 / 横幅 / 轻提示 ---------------- */
const ROLE_LABELS = { admin: "管理员", teacher: "教师", student: "学生" };

// api.js 未加载（脚本缺失/被误改）时也不能让页面白屏
function ovApi() {
  return (window.OV && window.OV.api) || null;
}

// 顶栏数据状态：绿点=服务端已同步，红点=离线兜底
function setNetStatus(online, text) {
  const dot = document.getElementById("netDot");
  const label = document.getElementById("netStatusText");
  if (dot) dot.classList.toggle("off", !online);
  if (label) label.textContent = text || (online ? "服务端已同步" : "离线模式");
}

// 顶栏用户信息：头像首字母 + displayName + 中文角色
function renderTopbar(user) {
  if (!user) return;
  const name = String(user.displayName || user.username || "用户");
  const avatar = document.getElementById("userAvatar");
  const nameEl = document.getElementById("userName");
  const roleEl = document.getElementById("userRole");
  if (avatar) avatar.textContent = Array.from(name)[0] || "我";
  if (nameEl) nameEl.textContent = name;
  if (roleEl) roleEl.textContent = ROLE_LABELS[user.role] || "用户";
}

// 页面级错误/降级横幅（#appAlert，默认由 .app-alert 隐藏）
function showAlert(html, isErr) {
  const el = document.getElementById("appAlert");
  if (!el) return;
  el.className = "app-alert show" + (isErr ? " err" : "");
  el.innerHTML = '<span aria-hidden="true">' + (isErr ? "⚠️" : "ℹ️") + "</span><span>" + html + "</span>";
}

function hideAlert() {
  const el = document.getElementById("appAlert");
  if (!el) return;
  el.className = "app-alert";
  el.innerHTML = "";
}

let toastTimer = null;
function toast(text, isErr) {
  let el = document.getElementById("ovToast");
  if (!el) {
    el = document.createElement("div");
    el.id = "ovToast";
    el.className = "toast";
    el.setAttribute("role", "status");
    el.setAttribute("aria-live", "polite");
    document.body.appendChild(el);
  }
  el.textContent = text;
  el.className = "toast show" + (isErr ? " err" : "");
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => {
    el.className = "toast" + (isErr ? " err" : "");
  }, 2600);
}

function isUnauthorized(err) {
  return !!(err && err.status === 401);
}

// 校验 /api/report 数据形状，结构异常时按接口失败降级，避免渲染白屏
function validDataset(data) {
  return !!(
    data &&
    data.meta &&
    Array.isArray(data.sessions) &&
    data.sessions.length &&
    Array.isArray(data.students) &&
    data.students.length
  );
}

/* ---------------- 时段主题：只影响问候语与夜间玻璃 ---------------- */
// 天空背景由天气渐变层（style.css 的 .bg-scene）控制，时段不再写天空色变量
const THEMES = [
  { from: 5, to: 8, greet: "早上好，早八人" },
  { from: 8, to: 12, greet: "上午好" },
  { from: 12, to: 14, greet: "中午好" },
  { from: 14, to: 18, greet: "下午好" },
  { from: 18, to: 20, greet: "傍晚好" },
  { from: 20, to: 29, greet: "晚上好，早点休息" },
  { from: 0, to: 5, greet: "夜深了" },
];

/* 玻璃主题：自动（随时间）/ 浅色 / 深色 手动切换 */
const GLASS_KEY = "glassThemeOverride";
// 隐私模式 / 禁用站点存储时 localStorage 会抛异常，回退到内存变量
let glassOverride = "auto";
try {
  glassOverride = localStorage.getItem(GLASS_KEY) || "auto";
} catch (err) { /* 忽略，用默认值 */ }
if (!["auto", "light", "dark"].includes(glassOverride)) glassOverride = "auto";
function applyGlassTheme() {
  const h = new Date().getHours();
  const autoNight = h >= 20 || h < 5;
  const night = glassOverride === "auto" ? autoNight : glassOverride === "dark";
  document.body.classList.toggle("night", night);
}
function bindGlassSwitch() {
  const box = document.getElementById("glassSwitch");
  if (!box) return;
  const sync = () =>
    box.querySelectorAll("button").forEach((b) =>
      b.classList.toggle("active", b.dataset.glass === glassOverride));
  sync();
  box.querySelectorAll("button").forEach((b) => {
    b.addEventListener("click", () => {
      glassOverride = b.dataset.glass;
      try { localStorage.setItem(GLASS_KEY, glassOverride); } catch (err) { /* 忽略 */ }
      applyGlassTheme();
      sync();
      renderAll(DATA); // 图表文字颜色随主题重绘
    });
  });
}

function applyTimeTheme() {
  const now = new Date();
  const h = now.getHours();
  const theme = THEMES.find((t) => h >= t.from && h < t.to) || THEMES[5];
  applyGlassTheme();

  const week = ["周日", "周一", "周二", "周三", "周四", "周五", "周六"][now.getDay()];
  const className = (DATA && DATA.meta && DATA.meta.className) || "早八线代班";
  document.getElementById("greeting").innerHTML =
    `${theme.greet}<small>${now.getMonth() + 1}月${now.getDate()}日 ${week} · ${className}</small>`;
}

/* ---------------- 天空装饰：星星（夜间）与银杏叶 ---------------- */
function buildSkyDecor() {
  const box = document.getElementById("skyDecor");
  for (let i = 0; i < 26; i++) {
    const s = document.createElement("i");
    s.className = "star";
    s.style.left = Math.random() * 100 + "%";
    s.style.top = Math.random() * 65 + "%";
    s.style.animationDelay = Math.random() * 3 + "s";
    box.appendChild(s);
  }
  for (let i = 0; i < 7; i++) {
    const l = document.createElement("i");
    l.className = "leaf-fall";
    l.style.left = 5 + Math.random() * 90 + "%";
    l.style.animationDuration = 9 + Math.random() * 8 + "s";
    l.style.animationDelay = -Math.random() * 14 + "s";
    l.style.width = l.style.height = 10 + Math.random() * 10 + "px";
    box.appendChild(l);
  }
}

/* ---------------- 汇总统计 ---------------- */
function computeStats(data) {
  const { sessions, students } = data;
  const totalSlots = sessions.reduce((s, x) => s + x.total, 0);
  const totalPresent = sessions.reduce((s, x) => s + x.present, 0);
  const totalLate = sessions.reduce((s, x) => s + x.late, 0);
  const totalEarly = sessions.reduce((s, x) => s + x.early, 0);
  const totalAbsent = sessions.reduce((s, x) => s + x.absent, 0);
  const totalLeave = sessions.reduce((s, x) => s + (x.leave || 0), 0);
  const avgRate = +(totalPresent / totalSlots * 100).toFixed(1);

  const latePersons = students.filter((s) => s.late > 5).length;
  const absentPersons = students.filter((s) => s.rate < 65).length;
  const bestStreak = Math.max(...students.map((s) => s.streak));
  const bestStudent = students.find((s) => s.streak === bestStreak);

  return {
    totalSlots, totalPresent, totalLate, totalEarly, totalAbsent, totalLeave,
    avgRate, latePersons, absentPersons, bestStreak, bestStudent,
  };
}

/* ---------------- 数字滚动（含隐藏标签页兜底） ---------------- */
function countUp(el, target, decimals, suffix) {
  const dur = 800;
  const start = performance.now();
  let done = false;
  const final = () => {
    el.textContent = target.toFixed(decimals) + (suffix || "");
  };
  // 后台标签页 rAF 被节流时，用定时器保证最终值落位
  const timer = setTimeout(() => {
    if (!done) {
      done = true;
      final();
    }
  }, dur + 400);
  function frame(now) {
    if (done) return;
    const t = Math.min(1, (now - start) / dur);
    const v = target * (1 - Math.pow(1 - t, 3));
    el.textContent = v.toFixed(decimals) + (suffix || "");
    if (t < 1) {
      requestAnimationFrame(frame);
    } else {
      done = true;
      clearTimeout(timer);
      final();
    }
  }
  requestAnimationFrame(frame);
}

/* ---------------- 渲染 ---------------- */
function renderAll(data) {
  const stats = computeStats(data);
  renderToday(data, stats);
  renderKpis(data, stats);
  renderLine(data);
  renderSeatMap(data);
  renderRank(data);
  // 详细视图处于打开状态时才渲染（display:none 下 canvas 尺寸为 0）
  if (!document.body.classList.contains("compact")) renderDetail(data, stats);
}

function renderDetail(data, stats) {
  renderDonut(data, stats);
  renderBars(data);
  renderHeatmap(data);
  renderAlerts(data, stats);
  renderSummary(data, stats);
}

/* ---------------- 最新场次大卡 ---------------- */
function renderToday(data, stats) {
  // 无接龙数据（excel_interface 通道）时回退到最后一场
  const L = data.latest || {
    session: data.sessions[data.sessions.length - 1],
    timeLabel: "最近一场",
    leaveNames: [],
    seats: null,
  };
  const s = L.session;
  const leaveNames = Array.isArray(L.leaveNames) ? L.leaveNames : [];
  document.getElementById("todayTitle").textContent = `${s.date} ${s.course} · ${L.timeLabel}`;
  countUp(document.getElementById("todayRate"), s.rate, 1, "%");
  document.getElementById("todayOf").textContent = `到场 ${s.present} / ${s.total} 人`;
  document.getElementById("todayChip").textContent = s.realtime ? "接龙已同步" : "服务端已同步";
  document.getElementById("todayMeta").innerHTML =
    `<div class="mini-stat ok"><b>${s.present}</b><span>到场</span></div>` +
    `<div class="mini-stat leave"><b>${s.leave || 0}</b><span>请假</span></div>` +
    `<div class="mini-stat late"><b>${s.late + s.absent}</b><span>迟到/缺勤</span></div>`;
  document.getElementById("todayNote").innerHTML =
    (leaveNames.length ? `请假：<b>${leaveNames.join("、")}</b>　·　` : "") +
    `全勤之星：<b>${stats.bestStudent.name}</b>（连续 ${stats.bestStreak} 次）`;
}

/* ---------------- KPI ---------------- */
const ICONS = {
  check: '<svg width="18" height="18" viewBox="0 0 24 24" fill="none"><path d="M4 12.5l5 5L20 6.5" stroke="#5f7f42" stroke-width="3" stroke-linecap="round" stroke-linejoin="round"/></svg>',
  people: '<svg width="18" height="18" viewBox="0 0 24 24" fill="none"><circle cx="9" cy="8" r="3.4" stroke="#d9962c" stroke-width="2.4"/><path d="M2.8 19c.8-3.2 3.3-5 6.2-5s5.4 1.8 6.2 5" stroke="#d9962c" stroke-width="2.4" stroke-linecap="round"/><circle cx="17" cy="9" r="2.6" stroke="#d9962c" stroke-width="2.2"/><path d="M16.5 14.2c2.3.3 4 1.9 4.7 4.3" stroke="#d9962c" stroke-width="2.2" stroke-linecap="round"/></svg>',
  calendar: '<svg width="18" height="18" viewBox="0 0 24 24" fill="none"><rect x="3.5" y="5" width="17" height="15.5" rx="3" stroke="#4a8fb5" stroke-width="2.4"/><path d="M3.5 10h17M8 2.8V6.2M16 2.8V6.2" stroke="#4a8fb5" stroke-width="2.4" stroke-linecap="round"/></svg>',
  alert: '<svg width="18" height="18" viewBox="0 0 24 24" fill="none"><path d="M12 3.5L22 20H2L12 3.5z" stroke="#d9553a" stroke-width="2.4" stroke-linejoin="round"/><path d="M12 10v4.4" stroke="#d9553a" stroke-width="2.4" stroke-linecap="round"/><circle cx="12" cy="17.2" r="1.3" fill="#d9553a"/></svg>',
};

function renderKpis(data, stats) {
  const box = document.getElementById("kpis");
  box.innerHTML = "";
  const items = [
    { icon: ICONS.check, ic: "ic-green", v: stats.avgRate, d: 1, suffix: "%", cls: "v-green", label: "整体出勤率", spark: { values: data.sessions.map((s) => s.rate), color: "#2a9d8f" } },
    { icon: ICONS.people, ic: "ic-gold", v: stats.totalPresent, d: 0, cls: "v-gold", label: "累计到场人次" },
    { icon: ICONS.calendar, ic: "ic-blue", v: stats.totalLeave, d: 0, cls: "v-blue", label: "累计请假人次" },
    { icon: ICONS.alert, ic: "ic-red", v: stats.totalAbsent, d: 0, cls: "v-red", label: "累计缺勤人次" },
  ];
  items.forEach((it) => {
    const card = document.createElement("div");
    card.className = "kpi";
    card.innerHTML =
      `<div class="k-ic ${it.ic}">${it.icon}</div>` +
      `<div class="k-value ${it.cls}"></div>` +
      `<div class="k-label">${it.label}</div>`;
    box.appendChild(card);
    countUp(card.querySelector(".k-value"), it.v, it.d, it.suffix);
    if (it.spark) {
      const cv = document.createElement("canvas");
      cv.className = "k-spark";
      cv.style.width = "58px";
      cv.style.height = "20px";
      card.appendChild(cv);
      sparkline(cv, it.spark.values.slice(-14), it.spark.color);
    }
  });
}

/* ---------------- 图表 ---------------- */
// 用干净节点替换旧 canvas：丢弃旧事件监听与动画循环
function resetCanvas(id) {
  const old = document.getElementById(id);
  const fresh = old.cloneNode(false);
  old.replaceWith(fresh);
  return fresh;
}

function renderLine(data) {
  const tip = document.getElementById("lineTip");
  tip.style.display = "none";
  const points = data.sessions.map((s) => ({ label: s.date, value: s.rate, extra: s }));
  lineChart(resetCanvas("lineChart"), tip, points);
  // 折线标题的场次数跟随数据，导入不同 CSV 时不至于写着"近 30 场"
  const note = document.getElementById("lineNote");
  if (note) note.textContent = "近 " + data.sessions.length + " 场";
}

function renderDonut(data, stats) {
  const segs = [
    { label: "正常", value: stats.totalPresent, color: CHART_COLORS.mint },
    { label: "迟到", value: stats.totalLate, color: CHART_COLORS.amber },
    { label: "早退", value: stats.totalEarly, color: CHART_COLORS.magenta },
    { label: "请假", value: stats.totalLeave, color: CHART_COLORS.cyan },
    { label: "缺勤", value: stats.totalAbsent, color: CHART_COLORS.red },
  ].filter((s) => s.value > 0);
  donutChart(resetCanvas("donutChart"), segs, "总人次");
  const lg = document.getElementById("donutLegend");
  lg.innerHTML = segs
    .map((s) => `<span class="lg"><i style="background:${s.color}"></i>${s.label} <b>${s.value}</b></span>`)
    .join("");
}

function renderBars(data) {
  const weeks = [];
  data.sessions.forEach((s, i) => {
    const wi = Math.floor(i / 5);
    if (!weeks[wi]) weeks[wi] = 0;
    weeks[wi] += s.present;
  });
  const bars = weeks.map((v, i) => ({
    label: "W" + (i + 1),
    value: v,
    color: i % 2 ? CHART_COLORS.amber : CHART_COLORS.mint,
  }));
  barChart(resetCanvas("barChart"), bars);
}

function renderHeatmap(data) {
  const wrap = document.getElementById("heatmapGrid");
  wrap.innerHTML = "";
  const days = ["一", "二", "三", "四", "五"];
  wrap.appendChild(cellEl("hm-head", ""));
  days.forEach((d) => wrap.appendChild(cellEl("hm-head", "周" + d)));

  const weekCount = Math.ceil(data.sessions.length / 5);
  for (let w = 0; w < weekCount; w++) {
    wrap.appendChild(cellEl("hm-week", "W" + (w + 1)));
    for (let d = 0; d < 5; d++) {
      const s = data.sessions[w * 5 + d];
      const cell = document.createElement("div");
      if (!s) {
        cell.className = "hm-cell blank";
        wrap.appendChild(cell);
        continue;
      }
      cell.className = "hm-cell";
      const t = Math.min(1, Math.max(0, (s.rate - 60) / 40));
      const c = lerpColor([231, 111, 81], [42, 157, 143], t);
      cell.style.background = `rgb(${c[0]},${c[1]},${c[2]})`;
      if (s.rate >= 95) cell.style.boxShadow = "0 0 0 2px #fffdf7, 0 0 12px rgba(42,157,143,0.6)";
      cell.textContent = s.rate.toFixed(0);
      cell.title = `${s.date} ${s.course} · 出勤率 ${s.rate}% · 实到 ${s.present}/${s.total}`;
      wrap.appendChild(cell);
    }
  }
}

function cellEl(cls, text) {
  const el = document.createElement("div");
  el.className = cls;
  el.textContent = text;
  return el;
}

function lerpColor(a, b, t) {
  return a.map((v, i) => Math.round(v + (b[i] - v) * t));
}

/* ---------------- 座位分布图（接龙位置数据） ---------------- */
function renderSeatMap(data) {
  const wrap = document.getElementById("seatmap");
  if (!wrap) return;
  // 无座位数据时（excel_interface 通道）显示占位提示
  if (!data.latest || !data.latest.seats) {
    wrap.innerHTML = '<p style="font-size:12px;color:var(--ink-2);padding:8px 2px">暂无座位接龙数据。提供带位置的接龙（如"右侧第二排"）即可生成座位图。</p>';
    return;
  }
  const { seats, leaveNames = [], rows, cols, timeLabel, session } = data.latest;
  wrap.innerHTML = "";

  const podium = document.createElement("div");
  podium.className = "seat-podium";
  podium.textContent = "讲 台";
  wrap.appendChild(podium);

  const grid = document.createElement("div");
  grid.className = "seat-grid";
  cols.forEach((c) => {
    const el = document.createElement("div");
    el.className = "seat-col-label";
    el.textContent = c;
    grid.appendChild(el);
  });

  for (let r = 1; r <= rows; r++) {
    for (let c = 0; c < cols.length; c++) {
      const occupants = seats.filter((s) => s.row === r && s.col === c);
      const cell = document.createElement("div");
      if (occupants.length) {
        cell.className = "seat-cell";
        occupants.forEach((s) => {
          const nm = document.createElement("span");
          nm.className = "nm";
          nm.textContent = s.name + (s.note ? ` · ${s.note}` : "");
          cell.appendChild(nm);
        });
        cell.title = `${cols[c]} 第${r}排 · ${occupants.map((s) => s.name).join("、")}`;
      } else {
        cell.className = "seat-cell empty";
        cell.title = `${cols[c]} 第${r}排 · 空位`;
      }
      grid.appendChild(cell);
    }
  }
  wrap.appendChild(grid);

  const door = document.createElement("div");
  door.className = "seat-door";
  door.innerHTML = `<span>门</span>`;
  wrap.appendChild(door);

  const foot = document.createElement("div");
  foot.className = "seat-foot";
  foot.innerHTML =
    `<div class="seat-legend">` +
    `<span><i class="sq present"></i>到场 ${session.present}</span>` +
    `<span><i class="sq leave"></i>请假 ${session.leave}</span>` +
    `<span><i class="sq none"></i>空位</span>` +
    `</div>` +
    `<div class="seat-leave"><b>请假</b>${leaveNames.join("、")}</div>` +
    `<div class="seat-note">${session.date} ${session.course} · ${timeLabel} · 倒数第N排按 7-N 折算</div>`;
  wrap.appendChild(foot);
}

/* ---------------- 排行榜（可排序，简要模式隐藏部分列） ---------------- */
let rankSort = { key: "checkins", dir: -1 };
function renderRank(data) {
  const tbody = document.getElementById("rankBody");
  const rows = [...data.students].sort((a, b) => {
    const va = a[rankSort.key];
    const vb = b[rankSort.key];
    return (va > vb ? 1 : va < vb ? -1 : 0) * rankSort.dir;
  });
  tbody.innerHTML = rows
    .map((s, i) => {
      const st =
        s.status === "ok" ? '<span class="st ok">正常</span>'
        : s.status === "warn" ? '<span class="st warn">关注</span>'
        : '<span class="st bad">风险</span>';
      return `<tr>
        <td><span class="rank-no ${i < 3 ? "top" : ""}">${i + 1}</span></td>
        <td class="name">${s.name}${s.onLeave ? ' <span class="leave-tag">请假</span>' : ""}</td>
        <td>${s.rate}%</td>
        <td class="detail-only">${s.studentNo || s.id}</td>
        <td class="detail-only">${s.checkins}</td>
        <td class="detail-only">${s.late}</td>
        <td class="detail-only">${s.streak}</td>
        <td>${st}</td>
      </tr>`;
    })
    .join("");
  document.querySelectorAll("#rankTable th").forEach((th) => {
    th.classList.toggle("sorted", th.dataset.key === rankSort.key);
    th.textContent = th.dataset.label + (th.dataset.key === rankSort.key ? (rankSort.dir === -1 ? " ↓" : " ↑") : "");
  });
}

function bindRankSort() {
  document.querySelectorAll("#rankTable th").forEach((th) => {
    th.addEventListener("click", () => {
      const key = th.dataset.key;
      if (rankSort.key === key) rankSort.dir *= -1;
      else rankSort = { key, dir: -1 };
      // 用全局 DATA：换演示数据 / 导入 CSV 后排序仍针对当前数据，而非启动时的旧对象
      renderRank(DATA);
    });
  });
}

/* ---------------- 预警（友好文案） ---------------- */
function renderAlerts(data, stats) {
  const box = document.getElementById("alerts");
  box.innerHTML = "";
  const cards = [];

  data.students.filter((s) => s.status === "bad").forEach((s) =>
    cards.push({ cls: "crit", title: `${s.name} · 出勤率有点低`, body: `出勤率只有 <b>${s.rate}%</b>（低于 65%），建议找 TA 聊聊最近是不是遇到什么困难了。` }));
  data.students.filter((s) => s.status === "warn").forEach((s) =>
    cards.push({ cls: "warn", title: `${s.name} · 迟到常客`, body: `累计迟到 <b>${s.late}</b> 次，出勤率 <b>${s.rate}%</b>。提醒一下：早八的闹钟可以多定两个。` }));

  const dips = data.sessions.filter((s) => s.rate < 78 && !s.realtime);
  dips.forEach((s) =>
    cards.push({ cls: "info", title: `${s.date} ${s.course} · 集体摸鱼日`, body: `当天出勤率 <b>${s.rate}%</b>，实到 ${s.present}/${s.total}。看看是不是撞上了什么活动。` }));

  if (!cards.length) cards.push({ cls: "info", title: "一切正常", body: "这个周期没有任何预警，继续保持！" });

  cards.forEach((c) => {
    const el = document.createElement("div");
    el.className = `alert-card ${c.cls}`;
    el.innerHTML = `<div class="a-title">${c.title}</div><div class="a-body">${c.body}</div>`;
    box.appendChild(el);
  });
}

/* ---------------- 执行摘要（详细视图） ---------------- */
function renderSummary(data, stats) {
  const worst = [...data.sessions].sort((a, b) => a.rate - b.rate)[0];
  const best = [...data.sessions].sort((a, b) => b.rate - a.rate)[0];
  document.getElementById("summaryText").innerHTML =
    `统计周期 <b>${data.meta.period}</b>，共 <b>${data.meta.totalSessions}</b> 次签到、` +
    `<b>${data.meta.totalStudents}</b> 名同学，整体出勤率 <b>${stats.avgRate}%</b>。` +
    `最好的一场是 <b>${best.date}（${best.course}）</b>的 ${best.rate}%；` +
    `<b>${worst.date}</b> 只有 ${worst.rate}%，值得复盘。` +
    `<b>${stats.latePersons}</b> 名同学迟到偏多，<b>${stats.absentPersons}</b> 名同学出勤率低于 65%。` +
    `全勤之星是 <b>${stats.bestStudent.name}</b>，连续签到 <b>${stats.bestStreak}</b> 次，值得表扬。`;
}

/* ---------------- 数据导入 / 导出 ---------------- */
function exportCSV() {
  const rows = [
    ["日期", "课程", "应到", "实到", "迟到", "早退", "缺勤", "请假", "出勤率%"],
    ...DATA.sessions.map((s) => [s.date, s.course, s.total, s.present, s.late, s.early, s.absent, s.leave || 0, s.rate]),
    [],
    ["学号", "姓名", "签到次数", "迟到次数", "出勤率%", "最长连续", "状态"],
    ...DATA.students.map((s) => [s.studentNo || s.id, s.name, s.checkins, s.late, s.rate, s.streak, s.status]),
  ];
  const csv = "\ufeff" + rows.map((r) => r.join(",")).join("\r\n");
  const blob = new Blob([csv], { type: "text/csv;charset=utf-8" });
  const a = document.createElement("a");
  a.href = URL.createObjectURL(blob);
  a.download = `签到汇总_${DATA.meta.className}_${DATA.meta.generatedAt}.csv`;
  a.click();
  URL.revokeObjectURL(a.href);
  ioMsg("CSV 已导出，用 Excel 打开就能看", false);
}

function importCSV(file) {
  const reader = new FileReader();
  reader.onload = () => {
    try {
      const lines = String(reader.result).replace(/^\ufeff/, "").split(/\r?\n/).filter(Boolean);
      const headerIdx = lines.findIndex((l) => l.startsWith("日期"));
      if (headerIdx < 0) throw new Error("没找到场次表头（需要：日期,课程,应到,实到,…）");
      const sessions = [];
      for (let i = headerIdx + 1; i < lines.length; i++) {
        const cols = lines[i].split(",");
        if (cols.length < 4 || !cols[0] || cols[0] === "学号") break;
        const [date, course, total, present, late, early, absent, leave] = cols;
        const t = +total, p = +present;
        if (!t || Number.isNaN(p)) continue;
        // 合理性校验：实到不能超过应到
        if (p > t) throw new Error(`${date} 的数据有问题：实到 ${p} 人超过了应到 ${t} 人`);
        sessions.push({
          date, course, total: t, present: p,
          late: +late || 0, early: +early || 0, absent: +absent || 0, leave: +leave || 0,
          rate: +(p / t * 100).toFixed(1),
          weekday: (sessions.length % 5),
          avgTime: "07:52",
        });
      }
      if (!sessions.length) throw new Error("CSV 里没有有效的场次数据");
      DATA.sessions = sessions;
      DATA.meta.totalSessions = sessions.length;
      DATA.meta.period = `${sessions[0].date} ~ ${sessions[sessions.length - 1].date}`;
      // 导入的 CSV 只有场次数据：清掉接龙座位与最新场次信息，避免大卡/座位图继续显示旧数据
      DATA.latest = null;
      renderAll(DATA);
      ioMsg(`已导入 ${sessions.length} 场（仅本地预览，不会写入服务器）；学生表仍为原有数据`, false);
    } catch (err) {
      ioMsg("导入失败：" + err.message, true);
    }
  };
  reader.readAsText(file, "utf-8");
}

let ioMsgTimer = null;
function ioMsg(text, isErr) {
  const el = document.getElementById("ioMsg");
  el.textContent = text;
  el.className = "io-msg" + (isErr ? " err" : "");
  clearTimeout(ioMsgTimer);
  ioMsgTimer = setTimeout(() => (el.textContent = ""), 4000);
}

/* ---------------- 视图切换 ---------------- */
function bindViewToggle() {
  const btnC = document.getElementById("btnCompact");
  const btnD = document.getElementById("btnDetail");
  function setView(compact) {
    document.body.classList.toggle("compact", compact);
    btnC.classList.toggle("active", compact);
    btnD.classList.toggle("active", !compact);
    if (!compact) renderDetail(DATA, computeStats(DATA));
  }
  btnC.addEventListener("click", () => setView(true));
  btnD.addEventListener("click", () => setView(false));
}

/* ---------------- 天气引擎（61 号楼房檐 + 雨雪物理） ---------------- */
let WX = null;
function bindWeather() {
  if (window.WeatherFX) {
    WX = window.WeatherFX.mount("weatherFx");
  }
  if (!WX) return;
  const switchBox = document.getElementById("wxSwitch");
  const autoBtn = switchBox.querySelector('[data-wx="auto"]');
  // 同步天气天空层（四套 CSS 渐变交叉淡入）
  function setScene(m) {
    document.querySelectorAll(".bg-scene").forEach((el) => {
      el.classList.toggle("on", el.dataset.wx === m);
    });
  }
  // 标记自动模式当前选中的天气
  function markAuto() {
    switchBox.querySelectorAll("button").forEach((b) => b.classList.remove("active"));
    autoBtn.classList.add("active");
    autoBtn.textContent =
      "自动·" + { sunny: "晴", cloudy: "阴", rain: "雨", snow: "雪" }[WX.getMode()];
  }
  setScene(WX.getMode());
  markAuto();
  switchBox.querySelectorAll("button").forEach((btn) => {
    btn.addEventListener("click", () => {
      const wx = btn.dataset.wx;
      if (wx === "auto") {
        // 重新摇一个天气
        const pool = ["sunny", "cloudy", "rain", "snow"];
        WX.setMode(pool[Math.floor(Math.random() * pool.length)]);
        setScene(WX.getMode());
        markAuto();
      } else {
        WX.setMode(wx);
        setScene(wx);
        switchBox.querySelectorAll("button").forEach((b) => b.classList.remove("active"));
        btn.classList.add("active");
        autoBtn.textContent = "自动";
      }
    });
  });
}

/* ---------------- 启动（联网版） ---------------- */
function bindIo() {
  document.getElementById("btnExport").addEventListener("click", exportCSV);
  document.getElementById("fileImport").addEventListener("change", (e) => {
    if (e.target.files[0]) importCSV(e.target.files[0]);
    e.target.value = "";
  });
  document.getElementById("btnReroll").addEventListener("click", refreshReport);
}

function bindLogout() {
  const btn = document.getElementById("btnLogout");
  if (!btn) return;
  btn.addEventListener("click", async () => {
    if (btn.disabled) return;
    btn.disabled = true;
    btn.textContent = "退出中…";
    try {
      const api = ovApi();
      if (api) await api.logout(); // 内部总是清理本地会话（网络失败也不阻塞退出）
    } catch (err) {
      // 忽略：本地 token 已由 api.logout 的 finally 清理
    }
    window.location.replace("login.html");
  });
}

function bindResize() {
  let resizeTimer;
  window.addEventListener("resize", () => {
    clearTimeout(resizeTimer);
    resizeTimer = setTimeout(() => {
      if (DATA) renderAll(DATA);
    }, 160);
  });
}

// #btnReroll → 重新拉取服务端数据并渲染；失败保留当前数据并提示
async function refreshReport() {
  const btn = document.getElementById("btnReroll");
  if (btn && btn.disabled) return;
  const api = ovApi();
  if (!api) {
    toast("API 客户端未加载，无法刷新数据", true);
    return;
  }
  const label = btn ? btn.textContent : "";
  if (btn) {
    btn.disabled = true;
    btn.textContent = "刷新中…";
  }
  try {
    const data = await api.report();
    if (!validDataset(data)) throw new Error("服务端数据格式异常");
    DATA = data;
    applyTimeTheme();
    renderAll(DATA);
    hideAlert();
    setNetStatus(true, "服务端已同步");
    toast("数据已刷新", false);
  } catch (err) {
    if (isUnauthorized(err)) {
      api.redirectToLogin("index.html");
      return;
    }
    setNetStatus(false, "离线模式");
    toast("刷新失败：" + ((err && err.message) || "未知错误") + "，已保留当前数据", true);
  } finally {
    if (btn) {
      btn.disabled = false;
      btn.textContent = label || "刷新数据";
    }
  }
}

// 接口失败（非 401）时的离线兜底：顶部横幅 + 本地演示数据，页面不白屏
function fallbackToDemo(message) {
  setNetStatus(false, "离线模式");
  showAlert(message, true);
  DATA = generateDataset(SEED);
  applyTimeTheme();
  renderAll(DATA);
}

async function boot() {
  // 1) 本地演示数据先就位：网络请求期间/失败时页面都不白屏
  DATA = generateDataset(SEED);
  const api = ovApi();
  const cachedUser = api && api.getUser ? api.getUser() : null;
  if (cachedUser) renderTopbar(cachedUser);

  // 2) 与数据无关的 UI 绑定（主题/天气/玻璃/视图/排序/导入导出/退出/resize）
  applyTimeTheme();
  buildSkyDecor();
  bindWeather();
  bindGlassSwitch();
  bindViewToggle();
  bindRankSort();
  bindIo();
  bindLogout();
  bindResize();

  if (!api) {
    fallbackToDemo("未加载 API 客户端，已切换到本地演示数据（离线模式）");
    return;
  }

  // 3) 登录态校验：未登录/失效时 requireAuth 内部已 location.replace 到登录页
  try {
    const user = await api.requireAuth();
    renderTopbar(user);
  } catch (err) {
    if (isUnauthorized(err)) return; // 正在跳转登录页，不再渲染业务数据
    fallbackToDemo("无法连接服务器，已切换到本地演示数据（离线模式）");
    return;
  }

  // 4) 拉取服务端报告；失败（非 401）进入离线兜底
  setNetStatus(true, "正在同步…");
  try {
    const data = await api.report();
    if (!validDataset(data)) throw new Error("服务端数据格式异常");
    DATA = data;
    hideAlert();
    setNetStatus(true, "服务端已同步");
    applyTimeTheme();
  } catch (err) {
    if (isUnauthorized(err)) {
      api.redirectToLogin("index.html");
      return;
    }
    fallbackToDemo("无法连接服务器，已切换到本地演示数据（离线模式）");
    return;
  }

  renderAll(DATA);
}

document.addEventListener("DOMContentLoaded", () => {
  boot().catch((err) => {
    console.error("[OV] 启动失败", err);
    try {
      fallbackToDemo("启动失败，已切换到本地演示数据（离线模式）");
    } catch (inner) {
      console.error("[OV] 兜底渲染失败", inner);
    }
  });
});
