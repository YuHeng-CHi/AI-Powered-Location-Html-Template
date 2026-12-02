/* ============================================================
   sky.js · 天气粒子与屋檐物理引擎 v4
   参考 GitHub 开源实现（移植核心算法思想，本项目保持零依赖内联实现）：
   - SardineFish/raindrop-fx          雨滴终端速度、重力加速度（≈2400 px/s²）、
                                      碰撞水花与涟漪衰减
   - mubaidr/rainyday.js              雨线拖尾、按景深分层的雨滴（近大远小）
   - DrA1ex/physics-js                冲量式碰撞 + 恢复系数（屋檐反弹）
   - SnowSystemThreeJS                雪花 8 字飘摆、风力拖拽、按落点堆积
   v4 关键改动：
   1) 积雪不再画在内容层之上的全屏 canvas（旧版是一条贯穿页面的白色粗线），
      改为楼体层 canvas（#roofFx，位于楼体之上、页面内容之下），
      沿檐口用「高度图」累积成蓬松雪堆，局部起伏、停雪后融化。
   2) 雨滴撞屋檐的水花、涟漪、沿坡流水全部绘制在楼体层，真实贴着屋檐。
   3) 雨滴/雪花按景深 z 分层（尺寸、速度、透明度不同），雨滴带加速度，
      雪花随时间旋转，观感更真实。
   ============================================================ */

"use strict";

(function () {
  const REDUCED = window.matchMedia("(prefers-reduced-motion: reduce)").matches;

  /* ---------------- 楼体与檐口几何 ----------------
     assets/building_corner.svg（VTracer 矢量化 61 号楼，3072×1024）
     由 style.css / building.css 以背景引用，固定底部、宽高比 3:1。
     檐口归一化坐标（与楼图一致）：
       左檐 0.00→0.21（左端出画），右檐 0.21→0.99（翘角贴右缘），
       戗脊 0.205→0.295，尖峰在 0.25（鸱吻顶点 v≈0.04）。 */
  const BLD_ASPECT = 3;

  const lerp = (a, b, t) => a + (b - a) * t;
  const clamp01 = (t) => Math.max(0, Math.min(1, t));

  function leftEave(u) {
    const t = clamp01(u / 0.21);
    return lerp(0.69, 0.354, t) + 0.02 * Math.sin(Math.PI * t) - 0.02 * t * t;
  }
  function rightEave(u) {
    const t = clamp01((u - 0.21) / 0.78);
    return lerp(0.354, 0.97, t) + 0.02 * Math.sin(Math.PI * t) - 0.03 * t * t;
  }
  function hipRidge(u) {
    const t = 1 - Math.abs(u - 0.25) / 0.045;
    return 0.354 - clamp01(t) * 0.314;
  }

  // 每条檐口线离散为高度图（积雪按落点累积，而不是整条线拉平）
  const SEGMENTS = 120;
  function makeSurface(fn, from, to, maxDepth) {
    return {
      fn,
      from,
      to,
      maxDepth,
      heights: new Float32Array(SEGMENTS + 1),
      noise: Array.from({ length: 48 }, () => 0.72 + Math.random() * 0.56),
    };
  }
  const SURFACES = [
    makeSurface(leftEave, 0.0, 0.21, 34),
    makeSurface(rightEave, 0.21, 0.99, 34),
    makeSurface(hipRidge, 0.205, 0.295, 24),
  ];

  /* ---------------- 引擎 ---------------- */
  function createEngine(canvas) {
    const ctx = canvas.getContext("2d");
    let vw = 0;
    let vh = 0;
    let dpr = 1;
    let bld = { w: 0, h: 0, top: 0 }; // 楼体屏幕盒（fixed 底部）
    let roofW = 0;
    let roofH = 0;

    // 楼体特效层（积雪 / 水花 / 涟漪）：插到 #buildingImg 内，位于内容之下
    let roofCanvas = null;
    let rctx = null;

    let mode = "sunny";
    let running = true;
    let lastT = 0;
    let time = 0;

    let drops = [];
    let flakes = [];
    let splashes = []; // 楼体层水花粒子
    let ripples = []; // 楼体层涟漪
    let motes = [];
    let meltTimer = null;
    const GRAVITY = 2400; // px/s²（raindrop-fx 推荐量级）

    function ensureRoofCanvas() {
      const bldEl = document.getElementById("buildingImg");
      if (!bldEl) return;
      roofCanvas = document.getElementById("roofFx");
      if (!roofCanvas) {
        roofCanvas = document.createElement("canvas");
        roofCanvas.id = "roofFx";
        roofCanvas.setAttribute("aria-hidden", "true");
        roofCanvas.style.position = "absolute";
        roofCanvas.style.inset = "0";
        roofCanvas.style.width = "100%";
        roofCanvas.style.height = "100%";
        roofCanvas.style.pointerEvents = "none";
        roofCanvas.style.zIndex = "0";
        bldEl.appendChild(roofCanvas);
      }
      rctx = roofCanvas.getContext("2d");
    }

    /* -------- 风场：低频阵风 + 高频抖动（px/s 量级） -------- */
    function wind(t) {
      return (
        46 * Math.sin(t * 0.00021) +
        27 * Math.sin(t * 0.000047 + 1.7) +
        12 * Math.sin(t * 0.0011)
      );
    }

    function resizeRoof() {
      if (!roofCanvas) return;
      const bldEl = document.getElementById("buildingImg");
      const cssW = bldEl ? bldEl.clientWidth : vw;
      const cssH = bldEl ? bldEl.clientHeight : vw / BLD_ASPECT;
      roofW = cssW || vw;
      roofH = cssH || (vw / BLD_ASPECT);
      const rDpr = Math.min(2, window.devicePixelRatio || 1);
      roofCanvas.width = Math.max(1, Math.round(roofW * rDpr));
      roofCanvas.height = Math.max(1, Math.round(roofH * rDpr));
      rctx.setTransform(rDpr, 0, 0, rDpr, 0, 0);
    }

    function resize() {
      dpr = Math.min(2, window.devicePixelRatio || 1);
      vw = window.innerWidth;
      vh = window.innerHeight;
      if (!vw || !vh) {
        setTimeout(resize, 300);
        return;
      }
      canvas.width = Math.round(vw * dpr);
      canvas.height = Math.round(vh * dpr);
      canvas.style.width = vw + "px";
      canvas.style.height = vh + "px";
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);

      // 与 CSS 一致：width:100% + aspect-ratio:3/1 + bottom:0
      bld = { w: vw, h: vw / BLD_ASPECT, top: vh - vw / BLD_ASPECT };
      resizeRoof();
      seedParticles();
      if (REDUCED) requestAnimationFrame(frame);
    }

    /* -------- 粒子池：按视口面积给量，z 为景深 0.35–1 -------- */
    function seedParticles() {
      const area = vw * vh;
      const rainN = Math.min(190, Math.max(70, Math.round(area / 9500)));
      drops = Array.from({ length: rainN }, () => newDrop(true));
      const snowN = Math.min(170, Math.max(60, Math.round(area / 11000)));
      flakes = Array.from({ length: snowN }, () => newFlake(true));
      motes = Array.from({ length: 22 }, () => ({
        x: Math.random() * vw,
        y: Math.random() * vh,
        r: 1 + Math.random() * 2,
        vx: 8 + Math.random() * 15,
        vy: -4 - Math.random() * 8,
        a: 0.12 + Math.random() * 0.2,
        ph: Math.random() * Math.PI * 2,
      }));
      splashes = [];
      ripples = [];
    }

    function newDrop(anywhere) {
      const z = 0.35 + Math.random() * 0.65; // 景深
      const size = (0.6 + Math.random() * 1.6) * (0.7 + z * 0.5);
      return {
        x: Math.random() * (vw + 160) - 80,
        y: anywhere ? Math.random() * vh : -40 - Math.random() * 120,
        z,
        size,
        vy: (560 + size * 320) * z, // 终端速度 px/s，越大越快
        vx: 0,
      };
    }

    function newFlake(anywhere) {
      const z = 0.35 + Math.random() * 0.65;
      const r = (1.0 + Math.random() * 2.6) * (0.65 + z * 0.55);
      return {
        x: Math.random() * (vw + 100) - 50,
        y: anywhere ? Math.random() * vh : -20 - Math.random() * 60,
        z,
        r,
        vy: (50 + r * 26) * z, // 终端速度 px/s，大雪花稍快
        vx: 0,
        ph: Math.random() * Math.PI * 2,
        f: 0.55 + Math.random() * 1.0,
        amp: 10 + Math.random() * 20,
        rot: Math.random() * Math.PI * 2,
        vr: (Math.random() - 0.5) * 2.4,
      };
    }

    /* -------- 檐口求值与命中（屏幕坐标） -------- */
    function surfaceY(s, u) {
      return bld.top + s.fn(u) * bld.h;
    }

    function hitSurface(x, yPrev, yNext) {
      if (bld.w <= 0) return null;
      const uu = x / bld.w;
      if (uu < 0 || uu > 1) return null;
      for (const s of SURFACES) {
        if (uu < s.from || uu > s.to) continue;
        const y = surfaceY(s, uu);
        if (yPrev <= y && yNext >= y) {
          return { surface: s, u: uu, y, x };
        }
      }
      return null;
    }

    /* -------- 积雪：按落点累积到高度图，并缓慢向两侧扩散/融化 -------- */
    function addSnow(surface, u, amount) {
      const idx = Math.round(clamp01((u - surface.from) / (surface.to - surface.from)) * SEGMENTS);
      const layer = 0.5 + Math.random() * 0.5;
      surface.heights[idx] = Math.min(surface.maxDepth, surface.heights[idx] + amount * layer);
      // 落到相邻段的少量雪（自然滑落）
      if (idx > 0) surface.heights[idx - 1] = Math.min(surface.maxDepth, surface.heights[idx - 1] + amount * 0.18);
      if (idx < SEGMENTS) surface.heights[idx + 1] = Math.min(surface.maxDepth, surface.heights[idx + 1] + amount * 0.18);
    }

    function relaxSnow(dt) {
      const k = Math.min(1, 0.9 * dt);
      for (const s of SURFACES) {
        const h = s.heights;
        // 邻域平滑：雪堆边缘自然过渡
        for (let i = 1; i < SEGMENTS; i++) {
          const avg = (h[i - 1] + h[i + 1]) * 0.5;
          h[i] += (avg - h[i]) * 0.008 * k;
        }
      }
    }

    function meltSnow(dt, rate) {
      for (const s of SURFACES) {
        const h = s.heights;
        for (let i = 0; i < h.length; i++) {
          if (h[i] > 0) {
            h[i] = Math.max(0, h[i] - rate * dt * (0.6 + 0.8 * Math.random()));
          }
        }
      }
    }

    /* -------- 楼体层绘制：积雪雪堆 + 水花 + 涟漪 -------- */
    function drawPiles(dt) {
      if (!rctx) return;
      for (const s of SURFACES) {
        const h = s.heights;
        let i0 = -1;
        for (let i = 0; i <= SEGMENTS; i++) {
          const v = i <= SEGMENTS ? h[i] : 0;
          if (v > 0.45 && i0 < 0) i0 = i;
          const end = i === SEGMENTS || v <= 0.45;
          if (i0 >= 0 && end) {
            const i1 = i === SEGMENTS ? SEGMENTS : i - 1;
            const isHip = s === SURFACES[2];
            // 戗脊面窄且陡，雪堆会退化成细白线：只保留左右檐的积雪绘制
            if (!isHip && i1 - i0 >= 4) drawPileRun(s, i0, i1, h, true);
            i0 = -1;
          }
        }
      }
      drawSplashFx(dt);
    }

    function drawPileRun(s, i0, i1, h, showIcicles) {
      const top = [];
      const bottom = [];
      for (let i = i0; i <= i1; i++) {
        const u = s.from + (s.to - s.from) * (i / SEGMENTS);
        const x = u * roofW;
        const baseY = s.fn(u) * roofH;
        const height = Math.min(h[i], s.maxDepth);
        // 蓬松雪堆：顶部凹凸 + 檐口外沿略微下垂
        const bob = Math.sin(i * 0.85) * 1.1 + Math.sin(i * 2.3) * 0.5;
        top.push({ x, y: baseY - height - 0.8 + bob * 0.35 });
        bottom.push({ x, y: baseY + 1.2 });
      }
      rctx.beginPath();
      rctx.moveTo(top[0].x, top[0].y);
      for (let i = 1; i < top.length - 1; i++) {
        const mx = (top[i].x + top[i + 1].x) / 2;
        const my = (top[i].y + top[i + 1].y) / 2;
        rctx.quadraticCurveTo(top[i].x, top[i].y, mx, my);
      }
      const last = top[top.length - 1];
      rctx.lineTo(last.x, last.y);
      rctx.lineTo(bottom[bottom.length - 1].x, bottom[bottom.length - 1].y);
      for (let i = bottom.length - 1; i > 0; i--) {
        rctx.lineTo(bottom[i].x, bottom[i].y);
      }
      rctx.closePath();
      const g = rctx.createLinearGradient(0, top[0].y - 6, 0, bottom[bottom.length - 1].y + 2);
      g.addColorStop(0, "rgba(255,255,255,0.99)");
      g.addColorStop(0.55, "rgba(247,252,255,0.98)");
      g.addColorStop(1, "rgba(220,235,247,0.94)");
      rctx.fillStyle = g;
      rctx.fill();
      // 雪堆下缘的冷阴影
      rctx.beginPath();
      rctx.moveTo(bottom[0].x, bottom[0].y);
      for (let i = 1; i < bottom.length; i++) rctx.lineTo(bottom[i].x, bottom[i].y);
      rctx.strokeStyle = "rgba(110,138,164,0.5)";
      rctx.lineWidth = 1.4;
      rctx.stroke();
      // 屋檐冰凌：积雪较厚处垂下的小冰锥（增强真实感与可读性；戗脊不画）
      if (showIcicles) for (let i = i0; i <= i1; i += 3) {
        const hv = h[i];
        if (hv < 5) continue;
        if ((i * 37) % 11 >= 4) continue;
        const u = s.from + (s.to - s.from) * (i / SEGMENTS);
        const x = u * roofW;
        const baseY = s.fn(u) * roofH;
        const len = Math.min(6, 1.5 + hv * 0.35);
        rctx.beginPath();
        rctx.moveTo(x - 1.15, baseY - 1);
        rctx.lineTo(x + 1.15, baseY - 1);
        rctx.lineTo(x, baseY - 1 + len);
        rctx.closePath();
        rctx.fillStyle = "rgba(232,244,255,0.88)";
        rctx.fill();
      }
    }

    /* -------- 水花（楼体层）：雨滴撞檐口 / 地面 -------- */
    function spawnSplash(x, y, power, dirX, dirY) {
      const n = 4 + Math.floor(Math.random() * 4);
      for (let i = 0; i < n; i++) {
        splashes.push({
          x,
          y: y - 1,
          vx: dirX * (0.3 + Math.random() * 0.9) + (Math.random() - 0.5) * 90,
          vy: dirY * (0.35 + Math.random() * 0.9) - 40 - Math.random() * 90 * power,
          g: GRAVITY,
          life: 0.8 + Math.random() * 0.6,
          maxLife: 1,
          r: 0.8 + Math.random() * 1.8 * power,
        });
      }
      ripples.push({ x, y, r: 1, vr: 34 + power * 26, life: 1, maxLife: 1 });
      if (splashes.length > 700) splashes.splice(0, splashes.length - 700);
      if (ripples.length > 260) ripples.splice(0, ripples.length - 260);
    }

    function drawSplashFx(dt) {
      if (!rctx) return;
      const sec = Math.min(0.1, dt / 60);
      // 水花液滴：受真实重力，沿楼体层落回
      const alive = [];
      for (const p of splashes) {
        p.vy += p.g * sec;
        p.x += p.vx * sec;
        p.y += p.vy * sec;
        p.life -= sec;
        if (p.life > 0 && p.y < roofH + 8) {
          alive.push(p);
          rctx.beginPath();
          rctx.arc(p.x, p.y, p.r, 0, Math.PI * 2);
          rctx.fillStyle = "rgba(205,228,246," + (0.9 * Math.min(1, p.life * 2)).toFixed(3) + ")";
          rctx.fill();
        }
      }
      splashes = alive;
      // 涟漪：椭圆（透视压扁），阻尼扩散
      const aliveR = [];
      for (const p of ripples) {
        p.r += p.vr * sec;
        p.vr *= Math.pow(0.965, dt);
        p.life -= sec;
        if (p.life > 0) {
          aliveR.push(p);
          rctx.beginPath();
          rctx.ellipse(p.x, p.y, p.r, p.r * 0.38, 0, 0, Math.PI * 2);
          rctx.strokeStyle = "rgba(185,214,238," + (0.75 * p.life).toFixed(3) + ")";
          rctx.lineWidth = 1.3;
          rctx.stroke();
        }
      }
      ripples = aliveR;
    }

    /* -------- 雨：景深分层 + 加速度 + 檐口反弹水花 -------- */
    function updateRain(dt, t) {
      const w = wind(t);
      const sec = dt / 60;
      for (const d of drops) {
        const vx = w * (0.55 + d.z * 0.5);
        d.vx += (vx - d.vx) * 2.4 * sec;
        const yPrev = d.y;
        d.x += d.vx * sec;
        d.y += d.vy * sec;
        const hit = hitSurface(d.x, yPrev, d.y);
        if (hit) {
          // 沿檐口法线反弹（冲量模型）：n = normalize(-slope, 1)
          const eps = 2;
          const u2 = clamp01(hit.u + eps / bld.w);
          const slope = (hit.surface.fn(u2) - hit.surface.fn(hit.u)) * bld.h / eps;
          const nX = -slope;
          const nY = 1;
          const len = Math.hypot(nX, nY) || 1;
          const nx = nX / len;
          const ny = nY / len;
          const dot = d.vx * nx + d.vy * ny;
          const rest = 0.22 + Math.random() * 0.18;
          const rvx = (d.vx - 2 * dot * nx) * rest;
          const rvy = (d.vy - 2 * dot * ny) * rest;
          spawnSplash(d.x, hit.y - bld.top, 0.7 + d.size * 0.2, rvx, rvy);
          Object.assign(d, newDrop(false));
          continue;
        }
        // 落到视口底部（地面/楼体底部）：地面水花
        if (d.y > vh) {
          if (d.x > 0 && d.x < vw) spawnSplash(d.x, roofH, 0.9, 0, 60);
          Object.assign(d, newDrop(false));
          continue;
        }
        if (d.x < -80 || d.x > vw + 80) {
          Object.assign(d, newDrop(false));
          continue;
        }
        // 雨线：沿速度方向，长度与速度相关
        const k = 0.016 + d.z * 0.01;
        const lenX = d.vx * k;
        const lenY = d.vy * k;
        ctx.beginPath();
        ctx.moveTo(d.x, d.y);
        ctx.lineTo(d.x - lenX, d.y - lenY);
        ctx.strokeStyle = "rgba(168,204,236," + (0.16 + d.z * 0.28).toFixed(3) + ")";
        ctx.lineWidth = 0.6 + d.size * 0.45;
        ctx.stroke();
      }
    }

    /* -------- 雪：8 字飘摆 + 旋转 + 落点堆雪 -------- */
    function updateSnow(dt, t) {
      const w = wind(t) * 0.5;
      const sec = dt / 60;
      for (const f of flakes) {
        const yPrev = f.y;
        f.vx += (w * f.z - f.vx) * 1.6 * sec;
        f.x += (f.vx + Math.sin(t * 0.0022 * f.f + f.ph) * f.amp +
                Math.sin(t * 0.001 * f.f + f.ph * 2) * f.amp * 0.45) * sec;
        f.y += (f.vy + Math.sin(t * 0.0013 * f.f + f.ph) * f.vy * 0.12) * sec;
        f.rot += f.vr * sec;
        const hit = hitSurface(f.x, yPrev, f.y);
        if (hit) {
          addSnow(hit.surface, hit.u, f.r * 8);
          Object.assign(f, newFlake(false));
          continue;
        }
        if (f.y > vh + 10 || f.x < -50 || f.x > vw + 50) {
          Object.assign(f, newFlake(false));
          continue;
        }
        // 雪花：小半径画圆；大半径画六角星（带旋转）
        if (f.r < 1.9) {
          ctx.beginPath();
          ctx.arc(f.x, f.y, f.r * 1.9, 0, Math.PI * 2);
          ctx.fillStyle = "rgba(255,255,255,0.16)";
          ctx.fill();
          ctx.beginPath();
          ctx.arc(f.x, f.y, f.r, 0, Math.PI * 2);
          ctx.fillStyle = "rgba(255,255,255," + (0.55 + f.z * 0.4).toFixed(3) + ")";
          ctx.fill();
        } else {
          ctx.save();
          ctx.translate(f.x, f.y);
          ctx.rotate(f.rot);
          ctx.strokeStyle = "rgba(255,255,255," + (0.55 + f.z * 0.4).toFixed(3) + ")";
          ctx.lineWidth = 0.9;
          for (let a = 0; a < 6; a++) {
            ctx.beginPath();
            ctx.moveTo(0, 0);
            ctx.lineTo(Math.cos(a * Math.PI / 3) * f.r, Math.sin(a * Math.PI / 3) * f.r);
            ctx.stroke();
          }
          ctx.restore();
        }
      }
    }

    function updateSunny(dt, t) {
      const sec = dt / 60;
      for (const m of motes) {
        m.x += m.vx * sec;
        m.y += m.vy * sec + Math.sin(t * 0.001 + m.ph) * 0.04;
        if (m.x > vw + 10) m.x = -10;
        if (m.y < -10) m.y = vh + 10;
        const a = m.a * (0.7 + 0.3 * Math.sin(t * 0.002 + m.ph));
        ctx.beginPath();
        ctx.arc(m.x, m.y, m.r, 0, Math.PI * 2);
        ctx.fillStyle = "rgba(255,236,180," + a.toFixed(3) + ")";
        ctx.fill();
      }
    }

    function updateCloudy(dt, t) {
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
      time += dt;
      ctx.clearRect(0, 0, vw, vh);
      if (rctx) rctx.clearRect(0, 0, roofW, roofH);

      if (!REDUCED && scrollPaused) {
        // 滚动中就跳过本帧的重绘，只保留循环本身（开销极低）
        requestAnimationFrame(frame);
        return;
      }

      if (!REDUCED) {
        if (mode === "rain") updateRain(dt, t);
        else if (mode === "snow") updateSnow(dt, t);
        else if (mode === "sunny") updateSunny(dt, t);
        else if (mode === "cloudy") updateCloudy(dt, t);

        // 积雪：雪天缓慢平滑；非雪天融化
        if (mode === "snow") relaxSnow(dt);
        else meltSnow(dt, mode === "rain" ? 2.2 : 0.8);

        drawPiles(dt);
        requestAnimationFrame(frame);
      } else {
        drawPiles(1);
      }
    }

    document.addEventListener("visibilitychange", () => {
      const was = running;
      running = !document.hidden;
      if (running && !was) {
        lastT = performance.now();
        requestAnimationFrame(frame);
      }
    });

    ensureRoofCanvas();
    resize();
    window.addEventListener("resize", resize);

    // 滚动时暂停天空动画：整屏 canvas 每帧重绘会抢走合成器预算，
    // 表现为页面上下翻动“发涩”。滚停 180ms 后自动恢复。
    let scrollPaused = false;
    let scrollTimer = 0;
    window.addEventListener(
      "scroll",
      () => {
        scrollPaused = true;
        clearTimeout(scrollTimer);
        scrollTimer = setTimeout(() => {
          scrollPaused = false;
          lastT = performance.now();
        }, 180);
      },
      { passive: true }
    );

    requestAnimationFrame(frame);

    return {
      setMode(m) {
        mode = m;
        clearInterval(meltTimer);
        meltTimer = null;
        // 离开雪天后雪堆逐渐融化；雨天融化更快（由主循环处理）
        if (m !== "snow") {
          meltTimer = setInterval(() => {
            let done = true;
            SURFACES.forEach((s) => {
              for (let i = 0; i < s.heights.length; i++) {
                if (s.heights[i] > 0) {
                  s.heights[i] = Math.max(0, s.heights[i] - 0.22);
                  done = false;
                }
              }
            });
            if (done || mode === "snow") {
              clearInterval(meltTimer);
              meltTimer = null;
            }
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
    const pool = ["snow", "sunny", "cloudy", "rain"];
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
