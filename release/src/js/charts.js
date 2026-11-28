/* ============================================================
   charts.js · 纯手写 Canvas 图表库（零依赖，离线可用）
   - lineChart   折线图：渐变面积、网格、悬停十字线 + tooltip
   - donutChart  环形图：分段悬停扩张、中心总计
   - barChart    柱状图：分组/单色柱状
   - gaugeChart  仪表盘：弧线 + 雷达扫描指针
   - sparkline   迷你趋势线（KPI 卡片用）
   ============================================================ */

"use strict";

const CHART_COLORS = {
  cyan: "#5aa9e6",   // 晴空蓝（请假/信息）
  mint: "#2a9d8f",   // 海浪青（正常/主数据）
  amber: "#f4a83d",  // 暖阳金（迟到/提醒）
  red: "#e76f51",    // 珊瑚红（缺勤/预警）
  magenta: "#7b93c9",// 雾蓝（早退）
};


// 主题感知：读取画布所在卡片作用域的 CSS 变量（日间深墨蓝 / 夜间奶油白）
function themeVar(cv, name, fallback) {
  const v = getComputedStyle(cv).getPropertyValue(name).trim();
  return v || fallback;
}

const CHART_FONT = '"HarmonyOS Sans SC", "PingFang SC", "Microsoft YaHei", sans-serif';

// DPR 感知初始化：CSS 尺寸 → 物理像素
function setupCanvas(cv) {
  const dpr = window.devicePixelRatio || 1;
  const rect = cv.getBoundingClientRect();
  cv.width = Math.max(1, Math.round(rect.width * dpr));
  cv.height = Math.max(1, Math.round(rect.height * dpr));
  const ctx = cv.getContext("2d");
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  return { ctx, w: rect.width, h: rect.height };
}

function easeOutCubic(t) {
  return 1 - Math.pow(1 - t, 3);
}

// 入场动画驱动器：progress 0→1
function animate(duration, onFrame) {
  const start = performance.now();
  function frame(now) {
    const t = Math.min(1, (now - start) / duration);
    onFrame(easeOutCubic(t));
    if (t < 1) requestAnimationFrame(frame);
  }
  requestAnimationFrame(frame);
}

/* ------------------------------------------------------------
   折线图
   points: [{label, value, extra}] value 0-100
   ------------------------------------------------------------ */
function lineChart(cv, tipEl, points) {
  const PAD = { l: 46, r: 18, t: 16, b: 30 };
  let hoverIdx = -1;
  let geo = null; // 缓存几何信息供 hover 使用
  let progress = 1;

  function draw(prog) {
    const { ctx, w, h } = setupCanvas(cv);
    const iw = w - PAD.l - PAD.r;
    const ih = h - PAD.t - PAD.b;
    ctx.clearRect(0, 0, w, h);

    // 网格 + Y 轴刻度（0/25/50/75/100%）
    ctx.strokeStyle = themeVar(cv, "--chart-grid", "rgba(128,128,128,0.2)");
    ctx.lineWidth = 1;
    ctx.fillStyle = themeVar(cv, "--chart-tick", "#888");
    ctx.font = `9px ${CHART_FONT}`;
    ctx.textAlign = "right";
    const ticks = [0, 25, 50, 75, 100];
    ticks.forEach((tv) => {
      const y = PAD.t + ih - (tv / 100) * ih;
      ctx.beginPath();
      ctx.moveTo(PAD.l, y);
      ctx.lineTo(PAD.l + iw, y);
      ctx.stroke();
      ctx.fillText(tv + "%", PAD.l - 8, y + 3);
    });

    const n = points.length;
    const stepX = iw / (n - 1);
    const px = (i) => PAD.l + i * stepX;
    const py = (v) => PAD.t + ih - (v / 100) * ih;

    // X 轴标签（间隔抽稀，避免首尾重叠）
    ctx.textAlign = "center";
    const labelEvery = Math.ceil(n / 7);
    points.forEach((p, i) => {
      if (i % labelEvery === 0) {
        ctx.fillText(p.label, px(i), h - 10);
      }
    });

    // 裁剪进度动画：只画前 prog 比例的点
    const upto = Math.max(2, Math.ceil(n * prog));
    const visible = points.slice(0, upto);

    // 渐变面积
    const grad = ctx.createLinearGradient(0, PAD.t, 0, PAD.t + ih);
    grad.addColorStop(0, "rgba(42, 157, 143, 0.3)");
    grad.addColorStop(1, "rgba(42, 157, 143, 0)");
    ctx.beginPath();
    visible.forEach((p, i) => (i === 0 ? ctx.moveTo(px(i), py(p.value)) : ctx.lineTo(px(i), py(p.value))));
    ctx.lineTo(px(upto - 1), PAD.t + ih);
    ctx.lineTo(PAD.l, PAD.t + ih);
    ctx.closePath();
    ctx.fillStyle = grad;
    ctx.fill();

    // 折线
    ctx.beginPath();
    visible.forEach((p, i) => (i === 0 ? ctx.moveTo(px(i), py(p.value)) : ctx.lineTo(px(i), py(p.value))));
    ctx.strokeStyle = CHART_COLORS.mint;
    ctx.lineWidth = 2.5;
    ctx.lineJoin = "round";
    ctx.lineCap = "round";
    ctx.shadowColor = "rgba(42, 157, 143, 0.35)";
    ctx.shadowBlur = 6;
    ctx.stroke();
    ctx.shadowBlur = 0;

    // 数据点（末尾大点）
    visible.forEach((p, i) => {
      const isEnd = i === upto - 1;
      ctx.beginPath();
      ctx.arc(px(i), py(p.value), isEnd ? 4.5 : 2, 0, Math.PI * 2);
      ctx.fillStyle = CHART_COLORS.mint;
      ctx.fill();
      if (isEnd) {
        ctx.beginPath();
        ctx.arc(px(i), py(p.value), 9, 0, Math.PI * 2);
        ctx.strokeStyle = "rgba(42, 157, 143, 0.4)";
        ctx.lineWidth = 2;
        ctx.stroke();
      }
    });

    // 悬停十字线
    if (hoverIdx >= 0 && hoverIdx < n) {
      const x = px(hoverIdx);
      ctx.beginPath();
      ctx.moveTo(x, PAD.t);
      ctx.lineTo(x, PAD.t + ih);
      ctx.strokeStyle = "rgba(42, 157, 143, 0.35)";
      ctx.setLineDash([4, 4]);
      ctx.stroke();
      ctx.setLineDash([]);
      ctx.beginPath();
      ctx.arc(x, py(points[hoverIdx].value), 5, 0, Math.PI * 2);
      ctx.strokeStyle = CHART_COLORS.mint;
      ctx.lineWidth = 2;
      ctx.stroke();
    }

    geo = { px, py, iw };
  }

  function onMove(e) {
    if (!geo) return;
    const rect = cv.getBoundingClientRect();
    const x = e.clientX - rect.left - PAD.l;
    const n = points.length;
    const idx = Math.round((x / geo.iw) * (n - 1));
    if (idx >= 0 && idx < n) {
      hoverIdx = idx;
      draw(progress);
      const p = points[idx];
      tipEl.style.display = "block";
      tipEl.style.left = geo.px(idx) + 18 + "px";
      tipEl.style.top = Math.max(10, geo.py(p.value) - 60) + "px";
      tipEl.innerHTML =
        `<div class="t-date">${p.label} · ${p.extra.course}</div>` +
        `<div class="t-row"><span>出勤率</span><b>${p.value}%</b></div>` +
        `<div class="t-row"><span>实到</span><b>${p.extra.present}/${p.extra.total}</b></div>` +
        `<div class="t-row"><span>迟到 ${p.extra.late}</span><b>缺勤 ${p.extra.absent}</b></div>`;
    }
  }

  cv.addEventListener("mousemove", onMove);
  cv.addEventListener("mouseleave", () => {
    hoverIdx = -1;
    tipEl.style.display = "none";
    draw(progress);
  });

  animate(900, (t) => {
    progress = t;
    draw(t);
  });

  return {
    redraw() {
      progress = 1;
      draw(1);
    },
  };
}

/* ------------------------------------------------------------
   环形图
   segments: [{label, value, color}]
   几何（圆心/半径）每次绘制时从当前 rect 计算，resize 安全
   ------------------------------------------------------------ */
function donutChart(cv, segments, centerLabel) {
  const total = segments.reduce((s, x) => s + x.value, 0);
  let hoverIdx = -1;

  function metrics() {
    const rect = cv.getBoundingClientRect();
    const cx = rect.width / 2;
    const cy = rect.height / 2;
    const R = Math.min(rect.width, rect.height) / 2 - 18;
    const ir = R * 0.62;
    return { rect, cx, cy, R, ir };
  }

  function draw(prog) {
    const { ctx, w, h } = setupCanvas(cv);
    const m = metrics();
    ctx.clearRect(0, 0, w, h);
    let angle = -Math.PI / 2;
    segments.forEach((seg, i) => {
      const sweep = (seg.value / total) * Math.PI * 2 * prog;
      const expand = i === hoverIdx ? 6 : 0;
      ctx.beginPath();
      ctx.arc(m.cx, m.cy, m.R + expand, angle, angle + sweep);
      ctx.arc(m.cx, m.cy, m.ir + expand / 2, angle + sweep, angle, true);
      ctx.closePath();
      ctx.fillStyle = seg.color;
      ctx.shadowColor = seg.color;
      ctx.shadowBlur = i === hoverIdx ? 14 : 4;
      ctx.fill();
      ctx.shadowBlur = 0;
      // 分段间 2px 间隙
      ctx.beginPath();
      ctx.arc(m.cx, m.cy, m.R + expand + 1, angle, angle + 0.012);
      ctx.arc(m.cx, m.cy, m.ir - 1, angle + 0.012, angle, true);
      ctx.closePath();
      ctx.fillStyle = themeVar(cv, "--ink-3", "#bbb");
      ctx.fill();
      angle += sweep;
    });

    // 中心文本
    ctx.textAlign = "center";
    ctx.fillStyle = hoverIdx >= 0 ? segments[hoverIdx].color : themeVar(cv, "--ink", "#101c2e");
    ctx.font = `800 24px ${CHART_FONT}`;
    const big = hoverIdx >= 0 ? String(segments[hoverIdx].value) : String(total);
    ctx.fillText(big, m.cx, m.cy - 2);
    ctx.fillStyle = themeVar(cv, "--ink-2", "#666");
    ctx.font = `10px ${CHART_FONT}`;
    ctx.fillText(hoverIdx >= 0 ? segments[hoverIdx].label : centerLabel, m.cx, m.cy + 17);
  }

  cv.addEventListener("mousemove", (e) => {
    const m = metrics();
    const mx = e.clientX - m.rect.left - m.cx;
    const my = e.clientY - m.rect.top - m.cy;
    const dist = Math.hypot(mx, my);
    if (dist < m.ir || dist > m.R + 8) {
      if (hoverIdx !== -1) {
        hoverIdx = -1;
        draw(1);
      }
      return;
    }
    let a = Math.atan2(my, mx) + Math.PI / 2;
    if (a < 0) a += Math.PI * 2;
    let acc = 0;
    let idx = -1;
    segments.forEach((seg, i) => {
      const sweep = (seg.value / total) * Math.PI * 2;
      if (a >= acc && a < acc + sweep) idx = i;
      acc += sweep;
    });
    if (idx !== hoverIdx) {
      hoverIdx = idx;
      draw(1);
    }
  });
  cv.addEventListener("mouseleave", () => {
    hoverIdx = -1;
    draw(1);
  });

  animate(800, draw);
  return { redraw: () => draw(1) };
}

/* ------------------------------------------------------------
   柱状图
   bars: [{label, value, color}]
   ------------------------------------------------------------ */
function barChart(cv, bars) {
  function draw(prog) {
    const { ctx, w, h } = setupCanvas(cv);
    const PAD = { l: 40, r: 14, t: 14, b: 26 };
    const iw = w - PAD.l - PAD.r;
    const ih = h - PAD.t - PAD.b;
    ctx.clearRect(0, 0, w, h);

    const max = Math.max(...bars.map((b) => b.value)) * 1.1;

    // 网格
    ctx.strokeStyle = themeVar(cv, "--chart-grid", "rgba(128,128,128,0.2)");
    ctx.fillStyle = themeVar(cv, "--chart-tick", "#888");
    ctx.font = `9px ${CHART_FONT}`;
    ctx.textAlign = "right";
    for (let i = 0; i <= 4; i++) {
      const v = (max / 4) * i;
      const y = PAD.t + ih - (i / 4) * ih;
      ctx.beginPath();
      ctx.moveTo(PAD.l, y);
      ctx.lineTo(PAD.l + iw, y);
      ctx.stroke();
      ctx.fillText(Math.round(v), PAD.l - 6, y + 3);
    }

    const bw = (iw / bars.length) * 0.55;
    bars.forEach((b, i) => {
      const x = PAD.l + (iw / bars.length) * i + (iw / bars.length - bw) / 2;
      const bh = (b.value / max) * ih * prog;
      const y = PAD.t + ih - bh;
      const grad = ctx.createLinearGradient(0, y, 0, PAD.t + ih);
      grad.addColorStop(0, b.color);
      grad.addColorStop(1, b.color + "33");
      ctx.fillStyle = grad;
      ctx.fillRect(x, y, bw, bh);
      // 顶部亮线
      ctx.fillStyle = b.color;
      ctx.fillRect(x, y, bw, 2);
      // 标签
      ctx.fillStyle = themeVar(cv, "--chart-tick", "#888");
      ctx.textAlign = "center";
      ctx.fillText(b.label, x + bw / 2, h - 8);
      // 数值
      ctx.fillStyle = themeVar(cv, "--ink", "#101c2e");
      ctx.font = `700 10px ${CHART_FONT}`;
      ctx.fillText(b.value, x + bw / 2, y - 5);
    });
  }
  animate(800, draw);
  return { redraw: () => draw(1) };
}

/* ------------------------------------------------------------
   仪表盘 + 雷达扫描指针（持续动画）
   ------------------------------------------------------------ */
function gaugeChart(cv, value, color) {
  let sweepAngle = 0;

  function geo() {
    const rect = cv.getBoundingClientRect();
    return {
      cx: rect.width / 2,
      cy: rect.height / 2,
      R: Math.min(rect.width, rect.height) / 2 - 14,
    };
  }

  function frame() {
    if (!cv.isConnected) return; // 节点被替换时终止动画循环
    const { ctx: c, w, h } = setupCanvas(cv);
    const { cx, cy, R } = geo();
    c.clearRect(0, 0, w, h);

    const start = Math.PI * 0.75;
    const end = Math.PI * 2.25;
    const valueAngle = start + (end - start) * (value / 100);

    // 背景弧（分段刻度感）
    c.lineWidth = 10;
    c.lineCap = "butt";
    const SEGMENTS = 40;
    for (let i = 0; i < SEGMENTS; i++) {
      const a1 = start + ((end - start) / SEGMENTS) * i + 0.02;
      const a2 = start + ((end - start) / SEGMENTS) * (i + 1) - 0.02;
      const filled = a2 <= valueAngle;
      c.beginPath();
      c.arc(cx, cy, R, a1, a2);
      c.strokeStyle = filled ? color : "#1a2540";
      if (filled) {
        c.shadowColor = color;
        c.shadowBlur = 8;
      }
      c.stroke();
      c.shadowBlur = 0;
    }

    // 雷达扫描扇形（旋转的半透明楔子）
    const wedgeLen = Math.PI / 3;
    const grad = c.createRadialGradient(cx, cy, R * 0.4, cx, cy, R * 0.4 + 6);
    c.save();
    c.beginPath();
    c.moveTo(cx, cy);
    c.arc(cx, cy, R - 4, sweepAngle - wedgeLen, sweepAngle);
    c.closePath();
    c.fillStyle = "rgba(34, 211, 238, 0.08)";
    c.fill();
    // 扫描前沿亮线
    c.beginPath();
    c.moveTo(cx, cy);
    c.lineTo(cx + Math.cos(sweepAngle) * (R - 6), cy + Math.sin(sweepAngle) * (R - 6));
    c.strokeStyle = "rgba(34, 211, 238, 0.7)";
    c.lineWidth = 1.5;
    c.stroke();
    c.restore();
    void grad;

    // 中心数值
    c.textAlign = "center";
    c.fillStyle = color;
    c.font = `700 30px ${CHART_FONT}`;
    c.shadowColor = color;
    c.shadowBlur = 14;
    c.fillText(value.toFixed(1), cx, cy + 4);
    c.shadowBlur = 0;
    c.fillStyle = "#5a6b8c";
    c.font = `9px ${CHART_FONT}`;
    c.fillText("HEALTH INDEX", cx, cy + 22);

    sweepAngle += 0.02;
    requestAnimationFrame(frame);
  }
  const reduced = window.matchMedia("(prefers-reduced-motion: reduce)").matches;
  if (reduced) {
    // 静帧
    const staticDraw = () => {
      const { ctx: c, w, h } = setupCanvas(cv);
      const { cx, cy, R } = geo();
      c.clearRect(0, 0, w, h);
      const start = Math.PI * 0.75;
      const end = Math.PI * 2.25;
      const valueAngle = start + (end - start) * (value / 100);
      c.lineWidth = 10;
      for (let i = 0; i < 40; i++) {
        const a1 = start + ((end - start) / 40) * i + 0.02;
        const a2 = start + ((end - start) / 40) * (i + 1) - 0.02;
        c.beginPath();
        c.arc(cx, cy, R, a1, a2);
        c.strokeStyle = a2 <= valueAngle ? color : "#1a2540";
        c.stroke();
      }
      c.textAlign = "center";
      c.fillStyle = color;
      c.font = `700 30px ${CHART_FONT}`;
      c.fillText(value.toFixed(1), cx, cy + 4);
    };
    staticDraw();
    return { redraw: staticDraw };
  }
  frame();
  return { redraw() {} };
}

/* ------------------------------------------------------------
   迷你趋势线
   ------------------------------------------------------------ */
function sparkline(cv, values, color) {
  const { ctx, w, h } = setupCanvas(cv);
  ctx.clearRect(0, 0, w, h);
  const min = Math.min(...values);
  const max = Math.max(...values);
  const range = max - min || 1;
  const step = w / (values.length - 1);
  ctx.beginPath();
  values.forEach((v, i) => {
    const x = i * step;
    const y = h - 3 - ((v - min) / range) * (h - 6);
    i === 0 ? ctx.moveTo(x, y) : ctx.lineTo(x, y);
  });
  ctx.strokeStyle = color;
  ctx.lineWidth = 1.5;
  ctx.stroke();
  // 末端亮点
  const lastY = h - 3 - ((values[values.length - 1] - min) / range) * (h - 6);
  ctx.beginPath();
  ctx.arc(w - 2, lastY, 2.5, 0, Math.PI * 2);
  ctx.fillStyle = color;
  ctx.fill();
}
