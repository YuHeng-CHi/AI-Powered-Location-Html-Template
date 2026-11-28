/* ============================================================
   sky.js · 天气粒子引擎 v3（参考开源实现重写物理）
   参考：
   - rainyday.js（maroslaw/mubaidr）：重力模块 + 拖尾思想
   - SardineFish/raindrop-fx：真实重力加速度(px/s²)、扩散率参数
   - DrA1ex/physics-js：冲量式碰撞 + 积雪只在落点堆积
   - SnowSystemThreeJS：每片雪花的"8 字形"飘摆 + 风力拖拽
   物理要点：
   - 雨滴有尺寸→终端速度，风向阵风随时间变化
   - 雨滴撞击檐口沿表面法线反射（考虑坡度），带恢复系数
   - 水花液滴受真实重力加速度，涟漪阻尼扩散
   - 雪花终端速度随半径、8 字飘摆、向风速拖拽
   - 积雪只来自真实落点（不再全局自增长），停雪后融化
   零依赖，挂载到 window.WeatherFX
   ============================================================ */

"use strict";

(function () {
  const REDUCED = window.matchMedia("(prefers-reduced-motion: reduce)").matches;

  /* ---------------- 楼图与檐口几何 ----------------
     building_corner.png（3072x1024，宽高比 3:1，透明底）横跨底部全宽，
     CSS：width:100% + height:auto + bottom:0（保持比例，永不拉伸变形）。
     sky.js 用同一公式计算碰撞盒，物理与视觉一致。
     檐口在图内归一化坐标（3072x1024 生成图实测）：
     左檐 0.00→0.21（左端出画），右檐 0.21→0.99（翘角在画内贴右缘），
     戗脊尖峰在 0.25（鸱吻顶点 v≈0.04）。 */
  const BLD_ASPECT = 3;

  const lerp = (a, b, t) => a + (b - a) * t;

  // 左檐：图 u∈[0,0.21]，左端被画框裁切，向转角抬升，转角处微起翘
  function leftEave(u) {
    const t = Math.min(1, Math.max(0, u / 0.21));
    return lerp(0.69, 0.354, t) + 0.02 * Math.sin(Math.PI * t) - 0.02 * t * t;
  }
  // 右檐：图 u∈[0.21,0.99]，转角→右侧翘角（近大远小透视，贴右缘）
  function rightEave(u) {
    const t = Math.min(1, Math.max(0, (u - 0.21) / 0.78));
    return lerp(0.354, 0.97, t) + 0.02 * Math.sin(Math.PI * t) - 0.03 * t * t;
  }
  // 戗脊：图 u∈[0.205,0.295]，转角(0.21,0.354)→脊顶鸱吻(0.25,0.04) 尖峰
  function hipRidge(u) {
    const t = 1 - Math.abs(u - 0.25) / 0.045;
    return 0.354 - Math.min(1, Math.max(0, t)) * 0.314;
  }

  const SURFACES = [
    { fn: leftEave, from: 0.0, to: 0.21, depth: 0, max: 8, noise: [] },
    { fn: rightEave, from: 0.21, to: 0.99, depth: 0, max: 8, noise: [] },
    { fn: hipRidge, from: 0.205, to: 0.295, depth: 0, max: 5, noise: [] },
  ];
  // 预生成凹凸噪声，让积雪有自然起伏
  SURFACES.forEach((s) => {
    for (let i = 0; i < 40; i++) s.noise.push(0.75 + Math.random() * 0.5);
  });

  /* ---------------- 引擎 ---------------- */
  function createEngine(canvas) {
    const ctx = canvas.getContext("2d");
    let vw = 0, vh = 0, dpr = 1;
    let bld = { x: 0, y: 0, w: 0, h: 0 }; // 楼图的屏幕盒
    let mode = "sunny";
    let running = true;
    let lastT = 0;

    // 粒子池
    let drops = [];    // 雨滴
    let splashes = []; // 水花（反弹液滴 + 涟漪）
    let flakes = [];   // 雪花
    let motes = [];    // 晴天浮尘

    /* -------- 风场（阵风：低频摆动 + 高频抖动） -------- */
    function wind(t) {
      return (
        1.2 * Math.sin(t * 0.00021) +
        0.7 * Math.sin(t * 0.000047 + 1.7) +
        0.3 * Math.sin(t * 0.0011)
      ); // px/frame 量级
    }

    function resize() {
      dpr = Math.min(2, window.devicePixelRatio || 1);
      vw = window.innerWidth;
      vh = window.innerHeight;
      // 隐藏标签页/未渲染时尺寸为 0，稍后重试直到拿到真实视口
      if (!vw || !vh) {
        setTimeout(resize, 300);
        return;
      }
      canvas.width = Math.round(vw * dpr);
      canvas.height = Math.round(vh * dpr);
      canvas.style.width = vw + "px";
      canvas.style.height = vh + "px";
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      // 与 CSS 相同的公式：width:100vw + height:auto（2:1）+ bottom:0
      const bw = vw;
      const bh = vw / BLD_ASPECT;
      bld = { x: 0, y: vh - bh, w: bw, h: bh };
      seedParticles();
    }

    // 楼图归一化坐标 → 屏幕
    function X(u) { return bld.x + u * bld.w; }
    function Y(v) { return bld.y + v * bld.h; }

    function seedParticles() {
      const area = vw * vh;
      const rainN = Math.min(170, Math.max(70, Math.round(area / 10000)));
      drops = Array.from({ length: rainN }, () => newDrop(true));
      const snowN = Math.min(120, Math.max(55, Math.round(area / 15000)));
      flakes = Array.from({ length: snowN }, () => newFlake(true));
      motes = Array.from({ length: 22 }, () => ({
        x: Math.random() * vw,
        y: Math.random() * vh,
        r: 1 + Math.random() * 2,
        vx: 0.08 + Math.random() * 0.15,
        vy: -0.04 - Math.random() * 0.08,
        a: 0.12 + Math.random() * 0.2,
        ph: Math.random() * Math.PI * 2,
      }));
      splashes = [];
    }

    /* -------- 雨滴：尺寸越大终端速度越快（越大越显眼） -------- */
    function newDrop(anywhere) {
      const size = 0.6 + Math.random() * 1.4; // 0.6-2.0
      return {
        x: Math.random() * (vw + 120) - 60,
        y: anywhere ? Math.random() * vh : -30 - Math.random() * 80,
        vy: 6 + size * 4.5,      // 终端速度 px/frame
        size,                     // 影响透明度与线宽
      };
    }

    /* -------- 雪花：半径决定终端速度，8 字飘摆参数各自独立 -------- */
    function newFlake(anywhere) {
      const r = 1 + Math.random() * 1.8;
      return {
        x: Math.random() * (vw + 80) - 40,
        y: anywhere ? Math.random() * vh : -10 - Math.random() * 40,
        r,
        vy: 0.3 + r * 0.32,      // 终端下落速度（大雪花落得稍快）
        vx: 0,
        ph: Math.random() * Math.PI * 2,  // 飘摆相位
        f: 0.6 + Math.random() * 0.9,     // 飘摆频率
        amp: 0.5 + Math.random() * 0.9,   // 飘摆幅度
      };
    }

    /* ---------------- 檐口积雪（贴楼图檐口曲线） ---------------- */
    function drawSnowCaps() {
      SURFACES.forEach((s) => {
        if (s.depth < 0.4) return;
        ctx.beginPath();
        const n = s.noise.length;
        for (let i = 0; i < n; i++) {
          const u = s.from + ((s.to - s.from) * i) / (n - 1);
          const y = Y(s.fn(u)) - (s.depth * s.noise[i]) / 2;
          i === 0 ? ctx.moveTo(X(u), y) : ctx.lineTo(X(u), y);
        }
        ctx.strokeStyle = "rgba(255,255,255,0.92)";
        ctx.lineWidth = s.depth;
        ctx.lineJoin = "round";
        ctx.lineCap = "round";
        ctx.stroke();
      });
    }

    /* -------- 表面求值与坡度（屏幕坐标） -------- */
    function surfaceAt(s, x) {
      const u = (x - bld.x) / bld.w;
      if (u < s.from || u > s.to) return null;
      const y = Y(s.fn(u));
      // 数值坡度 dY/dX（屏幕坐标），用于反射法线
      const eps = 2;
      const u2 = (x + eps - bld.x) / bld.w;
      const slope = (Y(s.fn(Math.min(s.to, Math.max(s.from, u2)))) - y) / eps;
      return { y, slope, surface: s };
    }

    function roofHit(x, yPrev, yNext) {
      if (bld.w <= 0) return null;
      for (const s of SURFACES) {
        const hit = surfaceAt(s, x);
        if (!hit) continue;
        if (yPrev <= hit.y && yNext >= hit.y) return hit;
      }
      return null;
    }

    /* -------- 雨：终端速度 + 风向倾斜 + 檐口法线反射 -------- */
    function updateRain(dt, t) {
      const w = wind(t);
      ctx.beginPath();
      for (const d of drops) {
        const vx = w * (0.7 + d.size * 0.25); // 风向倾斜，大雨滴受风影响小
        const yPrev = d.y;
        d.x += vx * dt;
        d.y += d.vy * dt;
        const hit = roofHit(d.x, yPrev, d.y);
        if (hit) {
          // 沿表面法线反射：n = normalize(-slope, 1)
          const nX = -hit.slope;
          const nY = 1;
          const len = Math.hypot(nX, nY) || 1;
          const nx = nX / len, ny = nY / len;
          const dot = vx * nx + d.vy * ny;
          const rest = 0.25 + Math.random() * 0.2; // 恢复系数
          const rvx = (vx - 2 * dot * nx) * rest;
          const rvy = (d.vy - 2 * dot * ny) * rest;
          // 2-4 个反弹液滴，带随机抖动
          const n = 2 + Math.floor(Math.random() * 3);
          for (let i = 0; i < n; i++) {
            splashes.push({
              type: "drop",
              x: d.x + (Math.random() - 0.5) * 3,
              y: hit.y - 1,
              vx: rvx * (0.5 + Math.random() * 0.9) + (Math.random() - 0.5) * 1.6,
              vy: rvy * (0.6 + Math.random() * 0.8) - Math.random() * 1.2,
              g: 0.67, // 真实重力加速度 ≈2400px/s² @60fps（raindrop-fx 推荐值）
              life: 1,
              r: 0.6 + Math.random() * (d.size * 0.6),
            });
          }
          splashes.push({ type: "ring", x: d.x, y: hit.y, r: 1, alpha: 0.4 + d.size * 0.1 });
          Object.assign(d, newDrop(false));
          continue;
        }
        if (d.y > vh + 30 || d.x < -60 || d.x > vw + 60) {
          if (d.y > vh - 4 && d.x > 0 && d.x < vw) {
            splashes.push({ type: "ring", x: d.x, y: vh - 3, r: 1, alpha: 0.28 });
          }
          Object.assign(d, newDrop(false));
          continue;
        }
        // 雨痕沿速度方向（速度越快越细长）
        const k = (4 + d.size * 4) / d.vy;
        ctx.moveTo(d.x, d.y);
        ctx.lineTo(d.x - vx * k, d.y - d.vy * k);
        // 大雨滴单独描一次，形成深浅层次
        ctx.strokeStyle = `rgba(158,196,232,${0.3 + d.size * 0.18})`;
        ctx.lineWidth = 0.6 + d.size * 0.5;
        ctx.stroke();
        ctx.beginPath();
      }
    }

    function updateSplashes(dt) {
      splashes = splashes.filter((p) => {
        if (p.type === "ring") {
          p.r += 0.55 * dt;
          p.alpha -= 0.028 * dt; // 阻尼衰减
          if (p.alpha <= 0) return false;
          ctx.beginPath();
          ctx.arc(p.x, p.y, p.r, 0, Math.PI * 2);
          ctx.strokeStyle = `rgba(190,220,245,${p.alpha})`;
          ctx.lineWidth = 1;
          ctx.stroke();
          return true;
        }
        p.vy += p.g * dt;
        p.x += p.vx * dt;
        p.y += p.vy * dt;
        p.life -= 0.028 * dt;
        if (p.life <= 0 || p.y > vh) return false;
        ctx.beginPath();
        ctx.arc(p.x, p.y, p.r, 0, Math.PI * 2);
        ctx.fillStyle = `rgba(190,220,245,${0.75 * p.life})`;
        ctx.fill();
        return true;
      });
    }

    /* -------- 雪：终端速度 + 8 字飘摆 + 风力拖拽 + 落点堆积 -------- */
    function updateSnow(dt, t) {
      const w = wind(t) * 0.55;
      ctx.fillStyle = "rgba(255,255,255,0.85)";
      for (const f of flakes) {
        const yPrev = f.y;
        // 向风速拖拽（空气阻力），叠加 8 字形飘摆
        f.vx += (w - f.vx) * 0.03 * dt;
        f.x += (f.vx + Math.sin(t * 0.002 * f.f + f.ph) * f.amp +
                Math.sin(t * 0.001 * f.f + f.ph * 2) * f.amp * 0.5) * dt;
        f.y += (f.vy + Math.sin(t * 0.0013 * f.f + f.ph) * 0.12) * dt;
        const hit = roofHit(f.x, yPrev, f.y);
        if (hit) {
          // 积雪只来自真实落点
          hit.surface.depth = Math.min(hit.surface.max, hit.surface.depth + f.r * 0.045);
          Object.assign(f, newFlake(false));
          continue;
        }
        if (f.y > vh + 10 || f.x < -50 || f.x > vw + 50) {
          Object.assign(f, newFlake(false));
          continue;
        }
        ctx.beginPath();
        ctx.arc(f.x, f.y, f.r, 0, Math.PI * 2);
        ctx.fill();
      }
    }

    function updateSunny(dt, t) {
      for (const m of motes) {
        m.x += m.vx * dt;
        m.y += m.vy * dt + Math.sin(t * 0.001 + m.ph) * 0.05;
        if (m.x > vw + 10) m.x = -10;
        if (m.y < -10) m.y = vh + 10;
        const a = m.a * (0.7 + 0.3 * Math.sin(t * 0.002 + m.ph));
        ctx.beginPath();
        ctx.arc(m.x, m.y, m.r, 0, Math.PI * 2);
        ctx.fillStyle = `rgba(255,236,180,${a})`;
        ctx.fill();
      }
    }

    function updateCloudy(dt, t) {
      // 阴沉时少量慢速飘过的灰雾带（随风漂移）
      const w = wind(t);
      ctx.fillStyle = "rgba(160,175,195,0.05)";
      for (let i = 0; i < 3; i++) {
        const cx = ((t * 0.0001 * (20 + i * 8) * (1 + w * 0.3) + i * vw * 0.6) % (vw + 400)) - 200;
        const cy = vh * (0.12 + i * 0.09);
        ctx.beginPath();
        ctx.ellipse(cx, cy, 180, 34, 0, 0, Math.PI * 2);
        ctx.fill();
      }
    }

    /* ---------------- 主循环 ---------------- */
    function frame(t) {
      if (!running) return;
      const dt = Math.min(3, (t - lastT) / 16.7 || 1);
      lastT = t;
      ctx.clearRect(0, 0, vw, vh);

      drawSnowCaps();

      if (!REDUCED) {
        if (mode === "rain") updateRain(dt, t);
        else if (mode === "snow") updateSnow(dt, t);
        else if (mode === "sunny") updateSunny(dt, t);
        else if (mode === "cloudy") updateCloudy(dt, t);
        updateSplashes(dt);
      }
      requestAnimationFrame(frame);
    }

    document.addEventListener("visibilitychange", () => {
      const was = running;
      running = !document.hidden;
      if (running && !was) {
        lastT = performance.now();
        requestAnimationFrame(frame);
      }
    });

    resize();
    window.addEventListener("resize", resize);
    requestAnimationFrame(frame);

    return {
      setMode(m) {
        mode = m;
        // 离开下雪天气 → 积雪慢慢融化
        if (m !== "snow") {
          const melt = setInterval(() => {
            let done = true;
            SURFACES.forEach((s) => {
              if (s.depth > 0) {
                s.depth = Math.max(0, s.depth - 0.18);
                done = false;
              }
            });
            if (done || mode === "snow") clearInterval(melt);
          }, 90);
        }
      },
      getMode() {
        return mode;
      },
    };
  }

  /* ---------------- 自动选天气（按日期+时段伪随机，约 6 小时一切） ---------------- */
  function autoPick() {
    const now = new Date();
    const dayOfYear = Math.floor((now - new Date(now.getFullYear(), 0, 0)) / 86400000);
    const slot = Math.floor(now.getHours() / 6);
    const pool = ["snow", "sunny", "cloudy", "rain"]; // 哈尔滨初冬，雪打头阵
    return pool[(dayOfYear * 7 + slot * 3) % pool.length];
  }

  window.WeatherFX = {
    mount(canvasId) {
      const canvas = document.getElementById(canvasId);
      if (!canvas) return null;
      const engine = createEngine(canvas);
      engine.setMode(autoPick());
      return engine;
    },
  };
})();
