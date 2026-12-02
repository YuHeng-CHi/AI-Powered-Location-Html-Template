/* ============================================================
   login.js · 登录页交互
   - 时段问候 / 天气场景切换 / 液态玻璃切换（与 index 同一套 key 逻辑）
   - 登录表单：校验、加载态、密码可见、记住我、演示账号、错误提示
   - 已登录（本地 token 有效）自动跳转 index.html
   依赖：sky.js（window.WeatherFX）、api.js（window.OV.api）
   ============================================================ */

"use strict";

(function () {
  const GLASS_KEY = "glassThemeOverride";
  const TOKEN_KEY = "ov.token";
  // 允许登录后跳转的页面白名单（与 api.js 的 NEXT_PAGES 保持一致）
  const NEXT_PAGES = ["index.html", "login.html", "admin.html"];
  const NETWORK_ERROR = "无法连接服务器，请确认后端已启动";

  /* 时段主题：只影响问候语与夜间玻璃（与 app.js 保持一致） */
  const THEMES = [
    { from: 5, to: 8, greet: "早上好，早八人" },
    { from: 8, to: 12, greet: "上午好" },
    { from: 12, to: 14, greet: "中午好" },
    { from: 14, to: 18, greet: "下午好" },
    { from: 18, to: 20, greet: "傍晚好" },
    { from: 20, to: 29, greet: "晚上好，早点休息" },
    { from: 0, to: 5, greet: "夜深了" },
  ];
  const WX_POOL = ["sunny", "cloudy", "rain", "snow"];
  const WX_NAMES = { sunny: "晴", cloudy: "阴", rain: "雨", snow: "雪" };

  let glassOverride = "auto";
  let wxEngine = null;
  let submitting = false;
  let errorVisible = false;

  function byId(id) {
    return document.getElementById(id);
  }
  function getApi() {
    return (window.OV && window.OV.api) || null;
  }

  /* ---------------- 液态玻璃主题（localStorage key 与 index 相同） ---------------- */
  try {
    const saved = window.localStorage.getItem(GLASS_KEY);
    if (saved) glassOverride = saved;
  } catch (err) {
    /* 隐私模式 / 禁用站点存储：用默认值 */
  }
  if (!["auto", "light", "dark"].includes(glassOverride)) glassOverride = "auto";

  function applyGlassTheme() {
    const hour = new Date().getHours();
    const autoNight = hour >= 20 || hour < 5;
    const night = glassOverride === "auto" ? autoNight : glassOverride === "dark";
    document.body.classList.toggle("night", night);
  }

  function bindGlassSwitch() {
    const box = byId("glassSwitch");
    if (!box) return;
    const sync = () => {
      box.querySelectorAll("button").forEach((btn) => {
        btn.classList.toggle("active", btn.dataset.glass === glassOverride);
      });
    };
    sync();
    box.querySelectorAll("button").forEach((btn) => {
      btn.addEventListener("click", () => {
        glassOverride = btn.dataset.glass;
        try {
          window.localStorage.setItem(GLASS_KEY, glassOverride);
        } catch (err) {
          /* 忽略 */
        }
        applyGlassTheme();
        sync();
      });
    });
  }

  /* ---------------- 时段问候语 ---------------- */
  function applyTimeTheme() {
    const now = new Date();
    const hour = now.getHours();
    const theme = THEMES.find((item) => hour >= item.from && hour < item.to) || THEMES[5];
    const week = ["周日", "周一", "周二", "周三", "周四", "周五", "周六"][now.getDay()];
    const greeting = byId("greeting");
    if (greeting) {
      greeting.innerHTML =
        theme.greet +
        "<small>" +
        (now.getMonth() + 1) +
        "月" +
        now.getDate() +
        "日 " +
        week +
        " · 课堂签到</small>";
    }
    applyGlassTheme();
  }

  /* ---------------- 天空装饰：星星（夜间）与飘落的银杏叶 ---------------- */
  function buildSkyDecor() {
    const box = byId("skyDecor");
    if (!box) return;
    for (let i = 0; i < 26; i++) {
      const star = document.createElement("i");
      star.className = "star";
      star.style.left = Math.random() * 100 + "%";
      star.style.top = Math.random() * 65 + "%";
      star.style.animationDelay = Math.random() * 3 + "s";
      box.appendChild(star);
    }
    for (let i = 0; i < 7; i++) {
      const leaf = document.createElement("i");
      leaf.className = "leaf-fall";
      leaf.style.left = 5 + Math.random() * 90 + "%";
      leaf.style.animationDuration = 9 + Math.random() * 8 + "s";
      leaf.style.animationDelay = -Math.random() * 14 + "s";
      leaf.style.width = leaf.style.height = 10 + Math.random() * 10 + "px";
      box.appendChild(leaf);
    }
  }

  /* ---------------- 天气：粒子引擎 + 四时天空层联动 ---------------- */
  function bindWeather() {
    if (!window.WeatherFX) return;
    wxEngine = window.WeatherFX.mount("weatherFx");
    if (!wxEngine) return;
    const box = byId("wxSwitch");
    if (!box) return;
    const autoBtn = box.querySelector('[data-wx="auto"]');
    if (!autoBtn) return;

    function setScene(mode) {
      document.querySelectorAll(".bg-scene").forEach((el) => {
        el.classList.toggle("on", el.dataset.wx === mode);
      });
    }
    function markAuto() {
      box.querySelectorAll("button").forEach((btn) => btn.classList.remove("active"));
      autoBtn.classList.add("active");
      autoBtn.textContent = "自动·" + (WX_NAMES[wxEngine.getMode()] || "晴");
    }

    setScene(wxEngine.getMode());
    markAuto();

    box.querySelectorAll("button").forEach((btn) => {
      btn.addEventListener("click", () => {
        const wx = btn.dataset.wx;
        if (wx === "auto") {
          wxEngine.setMode(WX_POOL[Math.floor(Math.random() * WX_POOL.length)]);
          setScene(wxEngine.getMode());
          markAuto();
        } else {
          wxEngine.setMode(wx);
          setScene(wx);
          box.querySelectorAll("button").forEach((item) => item.classList.remove("active"));
          btn.classList.add("active");
          autoBtn.textContent = "自动";
        }
      });
    });
  }

  /* ---------------- 错误提示（role=alert / aria-live=polite） ---------------- */
  function showError(message) {
    const box = byId("loginError");
    if (!box) return;
    box.textContent = message || "";
    box.classList.toggle("show", !!message);
    errorVisible = !!message;
    const invalid = message ? "true" : "false";
    ["username", "password"].forEach((id) => {
      const el = byId(id);
      if (el) el.setAttribute("aria-invalid", invalid);
    });
  }
  function clearError() {
    if (errorVisible) showError("");
  }

  /* ---------------- 加载态 ---------------- */
  function setLoading(loading) {
    submitting = loading;
    const btn = byId("btnLogin");
    const text = byId("btnLoginText");
    if (btn) {
      btn.disabled = loading;
      btn.classList.toggle("loading", loading);
      btn.setAttribute("aria-busy", String(loading));
    }
    if (text) text.textContent = loading ? "登录中…" : "登 录";
  }

  /* ---------------- 密码可见切换 ---------------- */
  function bindPasswordToggle() {
    const btn = byId("pwToggle");
    const input = byId("password");
    if (!btn || !input) return;
    btn.addEventListener("click", () => {
      const show = input.type === "password";
      input.type = show ? "text" : "password";
      btn.classList.toggle("on", show);
      btn.setAttribute("aria-pressed", String(show));
      const label = show ? "隐藏密码" : "显示密码";
      btn.setAttribute("aria-label", label);
      btn.setAttribute("title", label);
      input.focus({ preventScroll: true });
      try {
        input.setSelectionRange(input.value.length, input.value.length);
      } catch (err) {
        /* 某些输入类型不支持选区操作 */
      }
    });
  }

  /* ---------------- 演示账号一键填入（正式发布版已停用） ----------------
     登录页不再暴露默认口令；账号由管理员在后台「后台用户」中创建与分发。
     若确需临时排查，可解注释本函数与 boot() 中的调用，同时恢复 login.html 的
     演示账号区块（详见 login.html 内的注释说明）。 */
  // function bindDemoAccounts() {
  //   document.querySelectorAll(".auth-demo-item").forEach((btn) => {
  //     btn.addEventListener("click", () => {
  //       if (submitting) return;
  //       const usernameEl = byId("username");
  //       const passwordEl = byId("password");
  //       if (!usernameEl || !passwordEl) return;
  //       usernameEl.value = btn.dataset.user || "";
  //       passwordEl.value = btn.dataset.pass || "";
  //       showError("");
  //       passwordEl.focus({ preventScroll: true });
  //     });
  //   });
  // }

  /* ---------------- 跳转目标（?next= 白名单） ---------------- */
  function explicitNext() {
    try {
      const next = new URLSearchParams(window.location.search).get("next");
      if (next && NEXT_PAGES.includes(next)) return next;
    } catch (err) {
      /* 忽略非法查询串 */
    }
    return "";
  }

  function resolveNext() {
    return explicitNext() || "index.html";
  }

  /* 管理员默认直接进后台看板，普通用户留在签到首页 */
  async function resolveLanding(apiClient) {
    const explicit = explicitNext();
    if (explicit) return explicit;
    try {
      const me = await apiClient.me({ handleUnauthorized: false });
      const role = me && (me.role || (me.user && me.user.role));
      if (role === "admin") return "admin.html";
    } catch (err) {
      /* 取不到角色就按默认走 */
    }
    return "index.html";
  }

  /* ---------------- 表单提交 ---------------- */
  async function handleSubmit(event) {
    event.preventDefault();
    if (submitting) return;
    const apiClient = getApi();
    const usernameEl = byId("username");
    const passwordEl = byId("password");
    const username = usernameEl ? usernameEl.value.trim() : "";
    const password = passwordEl ? passwordEl.value : "";

    if (!apiClient) {
      showError(NETWORK_ERROR);
      return;
    }
    if (!username) {
      showError("请输入用户名");
      if (usernameEl) usernameEl.focus();
      return;
    }
    if (!password) {
      showError("请输入密码");
      if (passwordEl) passwordEl.focus();
      return;
    }

    const rememberEl = byId("remember");
    clearError();
    setLoading(true);
    try {
      await apiClient.login(username, password, !!(rememberEl && rememberEl.checked));
      window.location.replace(await resolveLanding(apiClient));
    } catch (err) {
      setLoading(false);
      const isNetwork = err && (err.status === 0 || err.code === "network_error");
      showError(isNetwork ? NETWORK_ERROR : (err && err.message) || "登录失败，请稍后重试");
    }
  }

  function bindGuestEntry() {
    const btn = byId("btnAccessEnter");
    const input = byId("accessCode");
    const hint = byId("accessHint");
    if (!btn || !input) return;
    const submit = async () => {
      const code = input.value.trim();
      if (hint) hint.style.display = "none";
      try {
        const resp = await fetch("/api/auth/access", {
          method: "POST",
          headers: { "Content-Type": "application/json; charset=utf-8" },
          credentials: "same-origin",
          body: JSON.stringify({ code: code })
        });
        const data = await resp.json().catch(() => ({}));
        if (!resp.ok) {
          if (hint) {
            hint.textContent = data.message || "口令不正确";
            hint.style.display = "block";
          }
          return;
        }
        window.location.href = "index.html";
      } catch (err) {
        if (hint) {
          hint.textContent = "网络异常，请稍后重试";
          hint.style.display = "block";
        }
      }
    };
    btn.addEventListener("click", submit);
    input.addEventListener("keydown", (e) => {
      if (e.key === "Enter") submit();
    });
  }

  function bindForm() {
    const form = byId("loginForm");
    if (!form) return;
    form.addEventListener("submit", handleSubmit);
    ["username", "password"].forEach((id) => {
      const el = byId(id);
      if (el) el.addEventListener("input", clearError);
    });
  }

  /* ---------------- 已存在有效登录态：直接进主页 ---------------- */
  async function checkExistingSession() {
    const apiClient = getApi();
    if (!apiClient || !apiClient.getToken()) return false;
    try {
      await apiClient.me({ handleUnauthorized: false });
      window.location.replace(await resolveLanding(apiClient));
      return true;
    } catch (err) {
      if (err && err.status === 401) {
        try {
          apiClient.clearSession();
        } catch (cleanupErr) {
          /* 忽略 */
        }
      }
      /* 网络异常时保留 token，让用户仍可手动登录 */
      return false;
    }
  }

  function prefillRemember() {
    const box = byId("remember");
    if (!box) return;
    try {
      if (window.localStorage.getItem(TOKEN_KEY)) box.checked = true;
    } catch (err) {
      /* 忽略 */
    }
  }

  /* ---------------- 启动 ---------------- */
  async function boot() {
    applyTimeTheme();
    buildSkyDecor();
    bindWeather();
    bindGlassSwitch();
    bindPasswordToggle();
    // bindDemoAccounts();   // 正式发布版：不提供演示账号一键填入
    bindGuestEntry();
  bindForm();
    prefillRemember();

    const redirected = await checkExistingSession();
    if (redirected) return;

    // 桌面端自动聚焦用户名；手机端不自动聚焦，避免键盘直接弹出遮挡页面
    if (window.matchMedia("(min-width: 720px)").matches) {
      const usernameEl = byId("username");
      if (usernameEl) usernameEl.focus({ preventScroll: true });
    }
  }

  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", boot);
  } else {
    boot();
  }
})();

/* ============================================================
   注册与绑定学生（v2.2）
   - 独立于登录脚本，避免改动原有登录逻辑
   - 注册成功即登录：服务端会同时下发 HttpOnly Cookie，下次打开免登录
   ============================================================ */
(function () {
  const loginForm = document.getElementById("loginForm");
  const pane = document.getElementById("registerPane");
  if (!loginForm || !pane) return;

  const $ = (id) => document.getElementById(id);
  const api = () => (window.OV && window.OV.api) || null;
  let rosterLoaded = false;
  let submitting = false;

  function setError(message) {
    const box = $("regError");
    if (!box) return;
    box.textContent = message || "";
    box.classList.toggle("show", !!message);
  }

  let titleSnapshot = null;

  function syncCardHeading(registerMode) {
    const title = document.getElementById("loginTitle");
    const sub = document.querySelector(".auth-card-sub");
    if (title && sub && !titleSnapshot) {
      titleSnapshot = { title: title.textContent, sub: sub.textContent };
    }
    if (!titleSnapshot) return;
    title.textContent = registerMode ? "注册并绑定学生" : titleSnapshot.title;
    sub.textContent = registerMode ? "选择你本人，注册后自动登录" : titleSnapshot.sub;
  }

  function showRegister(show) {
    loginForm.hidden = show;
    pane.hidden = !show;
    syncCardHeading(show);
    setError("");
    if (show) {
      loadRoster();
      const first = $("regStudent");
      if (first) first.focus({ preventScroll: true });
    }
  }

  async function loadRoster() {
    if (rosterLoaded) return;
    const select = $("regStudent");
    const hint = $("regRosterHint");
    const client = api();
    if (!client || !select) return;
    try {
      const data = await client.availableStudents();
      const list = (data && data.students) || [];
      select.innerHTML = "";
      if (!list.length) {
        select.innerHTML = "<option value=\"\">暂无可绑定的学生</option>";
        if (hint) hint.textContent = "名单里已经没有被注册的学生了，请联系老师核对名单。";
      } else {
        select.innerHTML = "<option value=\"\">请选择你本人…</option>";
        list.forEach((student) => {
          const option = document.createElement("option");
          option.value = student.studentNo;
          option.textContent = student.studentNo + " · " + student.name;
          select.appendChild(option);
        });
        if (hint) hint.textContent = "只显示还没有绑定账号的同学，共 " + list.length + " 人。";
      }
      rosterLoaded = true;
    } catch (err) {
      if (select) select.innerHTML = "<option value=\"\">名单加载失败</option>";
      if (hint) hint.textContent = (err && err.message) || "无法连接服务器";
    }
  }

  async function submitRegister(event) {
    event.preventDefault();
    if (submitting) return;
    const client = api();
    if (!client) { setError("API 客户端未加载"); return; }

    const studentNo = ($("regStudent") || {}).value || "";
    const username = (($("regUsername") || {}).value || "").trim();
    const password = ($("regPassword") || {}).value || "";
    const confirm = ($("regPassword2") || {}).value || "";
    const inviteCode = (($("regInvite") || {}).value || "").trim();

    if (!studentNo) { setError("请先选择你本人"); return; }
    if (username.length < 3) { setError("用户名至少 3 位"); return; }
    if (password.length < 8) { setError("密码至少 8 位"); return; }
    if (password !== confirm) { setError("两次输入的密码不一致"); return; }

    const button = $("btnRegister");
    const label = $("btnRegisterText");
    submitting = true;
    if (button) button.disabled = true;
    if (label) label.textContent = "注册中…";
    setError("");

    try {
      await client.register({ username, password, studentNo, inviteCode });
      window.location.replace("index.html");
    } catch (err) {
      setError((err && err.message) || "注册失败，请稍后重试");
      submitting = false;
      if (button) button.disabled = false;
      if (label) label.textContent = "注册并登录";
    }
  }

  function bind() {
    const toRegister = $("toRegister");
    const toLogin = $("toLogin");
    const form = $("registerForm");
    if (toRegister) toRegister.addEventListener("click", () => showRegister(true));
    if (toLogin) toLogin.addEventListener("click", () => showRegister(false));
    if (form) form.addEventListener("submit", submitRegister);
  }

  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", bind);
  } else {
    bind();
  }
})();
