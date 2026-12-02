
/* ============================================================
   qr.js · 极简二维码编码器（无依赖）
   支持：字节模式，纠错等级 M，版本 1~5（最多 84 字节）
   为什么只到 v5：签到链接就几十个字符，v5 足够；少一个版本区间
   就少一套分块交织规则，出错面小得多。
   输出：{ size, modules: Uint8Array(size*size) }，1=黑
   ============================================================ */
(function (global) {
  "use strict";

  // ---- GF(256) 乘法表，本原多项式 0x11D ----
  const EXP = new Uint8Array(512);
  const LOG = new Uint8Array(256);
  (function () {
    let x = 1;
    for (let i = 0; i < 255; i++) {
      EXP[i] = x;
      LOG[x] = i;
      x <<= 1;
      if (x & 0x100) x ^= 0x11d;
    }
    for (let i = 255; i < 512; i++) EXP[i] = EXP[i - 255];
  })();

  function gfMul(a, b) {
    if (a === 0 || b === 0) return 0;
    return EXP[LOG[a] + LOG[b]];
  }

  // ---- Reed-Solomon：求余式 ----
  function rsRemainder(data, degree) {
    const gen = [1];
    for (let i = 0; i < degree; i++) {
      const next = new Array(gen.length + 1).fill(0);
      for (let j = 0; j < gen.length; j++) {
        next[j] ^= gen[j];
        next[j + 1] ^= gfMul(gen[j], EXP[i]);
      }
      gen.length = 0;
      gen.push(...next);
    }
    const rem = new Array(degree).fill(0);
    for (const b of data) {
      const factor = b ^ rem[0];
      rem.shift();
      rem.push(0);
      for (let i = 0; i < degree; i++) rem[i] ^= gfMul(gen[i + 1], factor);
    }
    return rem;
  }

  // ---- 纠错等级 M、版本 1~5 的分块参数 ----
  const SPEC = {
    1: { blocks: 1, dataPer: 16, ecPer: 10, align: [] },
    2: { blocks: 1, dataPer: 28, ecPer: 16, align: [6, 18] },
    3: { blocks: 1, dataPer: 44, ecPer: 26, align: [6, 22] },
    4: { blocks: 2, dataPer: 32, ecPer: 18, align: [6, 26] },
    5: { blocks: 2, dataPer: 43, ecPer: 24, align: [6, 30] },
  };

  function pickVersion(byteLength) {
    for (let v = 1; v <= 5; v++) {
      const spec = SPEC[v];
      const capacityBits = spec.blocks * spec.dataPer * 8;
      if (4 + 8 + byteLength * 8 <= capacityBits) return v;
    }
    throw new Error("内容过长，最多 84 字节（版本 5 / 等级 M）");
  }

  function utf8Bytes(text) {
    const out = [];
    for (const b of new TextEncoder().encode(text)) out.push(b);
    return out;
  }

  // ---- 组装数据码字 ----
  function buildCodewords(bytes, version) {
    const spec = SPEC[version];
    const bits = [];
    const push = (val, len) => {
      for (let i = len - 1; i >= 0; i--) bits.push((val >>> i) & 1);
    };
    push(0b0100, 4);            // 字节模式
    push(bytes.length, 8);      // 版本 1~9：字符计数 8 位
    for (const b of bytes) push(b, 8);

    const totalData = spec.blocks * spec.dataPer;
    const capacity = totalData * 8;
    if (bits.length > capacity) throw new Error("数据超出容量");
    for (let i = 0; i < 4 && bits.length < capacity; i++) bits.push(0); // 终止符
    while (bits.length % 8 !== 0) bits.push(0);

    const data = [];
    for (let i = 0; i < bits.length; i += 8) {
      let v = 0;
      for (let j = 0; j < 8; j++) v = (v << 1) | bits[i + j];
      data.push(v);
    }
    const pad = [0xec, 0x11];
    for (let i = 0; data.length < totalData; i++) data.push(pad[i % 2]);

    // 分块 + 纠错
    const blocks = [];
    for (let b = 0; b < spec.blocks; b++) {
      const chunk = data.slice(b * spec.dataPer, (b + 1) * spec.dataPer);
      blocks.push({ data: chunk, ec: rsRemainder(chunk, spec.ecPer) });
    }

    // 交织
    const result = [];
    for (let i = 0; i < spec.dataPer; i++)
      for (const b of blocks) result.push(b.data[i]);
    for (let i = 0; i < spec.ecPer; i++)
      for (const b of blocks) result.push(b.ec[i]);
    return result;
  }

  // ---- 矩阵：功能图形 ----
  function placeFunctionPatterns(modules, size, version, fnMask) {
    const set = (x, y, dark) => {
      if (x < 0 || y < 0 || x >= size || y >= size) return;
      modules[y * size + x] = dark ? 1 : 0;
      // 关键：功能图形占的格子，无论黑白都不能再写数据
      fnMask[y * size + x] = 1;
    };

    // 三个定位图形（7×7）+ 分隔符
    for (const [ox, oy] of [[0, 0], [size - 7, 0], [0, size - 7]]) {
      for (let dy = -1; dy <= 7; dy++) {
        for (let dx = -1; dx <= 7; dx++) {
          const x = ox + dx, y = oy + dy;
          if (x < 0 || y < 0 || x >= size || y >= size) continue;
          const inRing = dx >= 0 && dx <= 6 && dy >= 0 && dy <= 6 &&
            (dx === 0 || dx === 6 || dy === 0 || dy === 6);
          const inCore = dx >= 2 && dx <= 4 && dy >= 2 && dy <= 4;
          set(x, y, inRing || inCore);
        }
      }
    }

    // 定时图形
    for (let i = 8; i < size - 8; i++) {
      set(i, 6, i % 2 === 0);
      set(6, i, i % 2 === 0);
    }

    // 校正图形
    const align = SPEC[version].align;
    for (const ay of align) {
      for (const ax of align) {
        if ((ax < 8 && ay < 8) || (ax > size - 9 && ay < 8) || (ax < 8 && ay > size - 9)) continue;
        for (let dy = -2; dy <= 2; dy++) {
          for (let dx = -2; dx <= 2; dx++) {
            const ring = Math.max(Math.abs(dx), Math.abs(dy));
            set(ax + dx, ay + dy, ring !== 1);
          }
        }
      }
    }

    // 固定的深色模块
    set(8, size - 8, true);
  }

  function reserveFormat(reserved, size) {
    const mark = (x, y) => { if (x >= 0 && y >= 0 && x < size && y < size) reserved[y * size + x] = 1; };
    for (let i = 0; i < 9; i++) { mark(8, i); mark(i, 8); }
    for (let i = 0; i < 8; i++) { mark(size - 1 - i, 8); mark(8, size - 1 - i); }
  }

  // ---- 数据放置（之字形）----
  function placeData(modules, reserved, size, codewords) {
    const bits = [];
    for (const cw of codewords) for (let i = 7; i >= 0; i--) bits.push((cw >>> i) & 1);

    let idx = 0;
    let upward = true;
    for (let right = size - 1; right >= 1; right -= 2) {
      if (right === 6) right = 5;
      for (let vert = 0; vert < size; vert++) {
        const y = upward ? size - 1 - vert : vert;
        for (let k = 0; k < 2; k++) {
          const x = right - k;
          if (reserved[y * size + x]) continue;
          const bit = idx < bits.length ? bits[idx] : 0;
          modules[y * size + x] = bit;
          idx++;
        }
      }
      upward = !upward;
    }
  }

  const MASKS = [
    (x, y) => (x + y) % 2 === 0,
    (x, y) => y % 2 === 0,
    (x, y) => x % 3 === 0,
    (x, y) => (x + y) % 3 === 0,
    (x, y) => (Math.floor(y / 2) + Math.floor(x / 3)) % 2 === 0,
    (x, y) => ((x * y) % 2) + ((x * y) % 3) === 0,
    (x, y) => (((x * y) % 2) + ((x * y) % 3)) % 2 === 0,
    (x, y) => (((x + y) % 2) + ((x * y) % 3)) % 2 === 0,
  ];

  function applyMask(modules, reserved, size, mask) {
    const fn = MASKS[mask];
    for (let y = 0; y < size; y++)
      for (let x = 0; x < size; x++) {
        if (reserved[y * size + x]) continue;
        if (fn(x, y)) modules[y * size + x] ^= 1;
      }
  }

  // ---- 格式信息：BCH(15,5) ----
  function formatBits(ecBits, mask) {
    let data = (ecBits << 3) | mask;
    let rem = data;
    for (let i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >>> 9) * 0x537);
    return ((data << 10) | rem) ^ 0x5412;
  }

  function writeFormat(modules, size, mask) {
    const bits = formatBits(0b00, mask); // 纠错等级 M = 00
    const bit = (i) => ((bits >>> i) & 1) === 1;
    const set = (x, y, v) => { modules[y * size + x] = v ? 1 : 0; };

    for (let i = 0; i <= 5; i++) set(8, i, bit(i));
    set(8, 7, bit(6));
    set(8, 8, bit(7));
    set(7, 8, bit(8));
    for (let i = 9; i <= 14; i++) set(14 - i, 8, bit(i));

    for (let i = 0; i <= 7; i++) set(size - 1 - i, 8, bit(i));
    for (let i = 8; i <= 14; i++) set(8, size - 15 + i, bit(i));
    set(8, size - 8, true); // 深色模块
  }

  // ---- 掩码惩罚评分 ----
  function penalty(modules, size) {
    let score = 0;
    const at = (x, y) => modules[y * size + x];

    for (let y = 0; y < size; y++) {
      let run = 1;
      for (let x = 1; x < size; x++) {
        if (at(x, y) === at(x - 1, y)) { run++; if (run === 5) score += 3; else if (run > 5) score += 1; }
        else run = 1;
      }
    }
    for (let x = 0; x < size; x++) {
      let run = 1;
      for (let y = 1; y < size; y++) {
        if (at(x, y) === at(x, y - 1)) { run++; if (run === 5) score += 3; else if (run > 5) score += 1; }
        else run = 1;
      }
    }
    for (let y = 0; y < size - 1; y++)
      for (let x = 0; x < size - 1; x++) {
        const c = at(x, y);
        if (c === at(x + 1, y) && c === at(x, y + 1) && c === at(x + 1, y + 1)) score += 3;
      }
    let dark = 0;
    for (let i = 0; i < modules.length; i++) dark += modules[i];
    const pct = (dark * 100) / modules.length;
    score += Math.floor(Math.abs(pct - 50) / 5) * 10;
    return score;
  }

  function encode(text, opts) {
    const forceMask = opts && typeof opts.mask === 'number' ? opts.mask : -1;
    const bytes = utf8Bytes(text);
    const version = pickVersion(bytes.length);
    const size = version * 4 + 17;
    const codewords = buildCodewords(bytes, version);

    let best = null;
    for (let mask = 0; mask < 8; mask++) {
      if (forceMask >= 0 && mask !== forceMask) continue;
      const modules = new Uint8Array(size * size);
      const reserved = new Uint8Array(size * size);
      placeFunctionPatterns(modules, size, version, reserved);
      reserveFormat(reserved, size);
      placeData(modules, reserved, size, codewords);
      applyMask(modules, reserved, size, mask);
      writeFormat(modules, size, mask);
      const p = penalty(modules, size);
      if (!best || p < best.penalty) best = { penalty: p, modules, mask };
    }
    return { size, modules: best.modules, mask: best.mask, version };
  }

  global.OVQR = { encode };
  if (typeof module !== "undefined" && module.exports) module.exports = { encode };
})(typeof window !== "undefined" ? window : globalThis);
