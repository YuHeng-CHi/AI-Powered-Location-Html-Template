/* ============================================================
   api.js · 联网版前端 API 客户端（登录态 / 会话 / 报告数据）
   全局对象：window.OV.api
   - token 优先 localStorage（勾选"记住我"），否则 sessionStorage
   - 401 统一清理本地会话并通知订阅者
   - 业务错误抛出 ApiError（含 status / code / message）
   ============================================================ */
(function () {
  "use strict";

  const TOKEN_KEY = "ov.token";
  const USER_KEY = "ov.user";
  const LOGIN_PAGE = "login.html";

  class ApiError extends Error {
    constructor(message, status, code) {
      super(message || "请求失败");
      this.name = "ApiError";
      this.status = status || 0;
      this.code = code || "";
    }
  }

  /* 站点存储可能被浏览器策略整体禁用：连 window.localStorage 这个属性本身都会抛异常，
     所以每次使用都在 try 里取对象，拿不到就当成"没有本地会话"，
     登录态交给服务端 Cookie 兜底（requireAuth 会先问一次 /api/auth/me）。 */
  function storage(kind) {
    try {
      const box = window[kind];
      if (!box || typeof box.getItem !== "function") return null;
      return box;
    } catch (err) {
      return null;
    }
  }
  function localStore() { return storage("localStorage"); }
  function sessionStore() { return storage("sessionStorage"); }

  function safeGet(box, key) {
    if (!box) return null;
    try { return box.getItem(key); } catch (err) { return null; }
  }
  function safeSet(box, key, value) {
    if (!box) return false;
    try { box.setItem(key, value); return true; } catch (err) { return false; }
  }
  function safeRemove(box, key) {
    if (!box) return;
    try { box.removeItem(key); } catch (err) { /* 忽略 */ }
  }

  function getToken() {
    return safeGet(localStore(), TOKEN_KEY) || safeGet(sessionStore(), TOKEN_KEY) || null;
  }

  function getUser() {
    const raw = safeGet(localStore(), USER_KEY) || safeGet(sessionStore(), USER_KEY);
    if (!raw) return null;
    try { return JSON.parse(raw); } catch (err) { return null; }
  }

  function isRemembered() {
    const box = localStore();
    return !!(safeGet(box, TOKEN_KEY) || safeGet(box, USER_KEY));
  }

  function setSession(token, user, remember) {
    clearSession();
    // 存不进本地也不报错：服务端 Cookie 会话仍然可用
    const box = remember ? localStore() : sessionStore();
    safeSet(box, TOKEN_KEY, token);
    if (user) safeSet(box, USER_KEY, JSON.stringify(user));
  }

  function clearSession() {
    [localStore(), sessionStore()].forEach((box) => {
      safeRemove(box, TOKEN_KEY);
      safeRemove(box, USER_KEY);
    });
  }

  const unauthorizedListeners = [];
  function onUnauthorized(callback) {
    if (typeof callback === "function") unauthorizedListeners.push(callback);
  }
  function notifyUnauthorized() {
    unauthorizedListeners.forEach((callback) => {
      try { callback(); } catch (err) { console.error("[OV] unauthorized listener error", err); }
    });
  }

  const NEXT_PAGES = ["index.html", "login.html", "admin.html"];

  function redirectToLogin(next) {
    const safeNext = NEXT_PAGES.indexOf(next) >= 0 ? next : "index.html";
    if (window.location.pathname.endsWith("/" + LOGIN_PAGE)) return;
    // 报告页（index）已对访客开放：未登录时静默忽略 401，不强制跳登录
    const path = window.location.pathname;
    if (path.endsWith("/index.html") || path === "/" ) return;
    window.location.replace(LOGIN_PAGE + "?next=" + encodeURIComponent(safeNext));
  }

  async function request(path, options) {
    const opts = options || {};
    const headers = Object.assign({ Accept: "application/json" }, opts.headers || {});
    let body;
    if (opts.body !== undefined) {
      headers["Content-Type"] = "application/json; charset=utf-8";
      body = JSON.stringify(opts.body);
    }
    if (opts.auth !== false) {
      const token = getToken();
      if (token) headers.Authorization = "Bearer " + token;
    }

    let response;
    try {
      response = await fetch(path, {
        method: opts.method || "GET",
        headers,
        body,
        cache: "no-store",
        credentials: "same-origin",
      });
    } catch (err) {
      throw new ApiError("无法连接服务器，请确认后端已启动", 0, "network_error");
    }

    const text = await response.text();
    let data = null;
    if (text) {
      try { data = JSON.parse(text); } catch (err) { data = null; }
    }

    if (response.status === 401 && opts.handleUnauthorized !== false) {
      clearSession();
      notifyUnauthorized();
    }

    // 协议 v2 兼容：/api/** 可能返回 { ok, data, error } 包络，
    // 也可能仍是旧平铺字段；这里统一合并成「顶层可直接取字段」的形状。
    if (data && typeof data === "object" && typeof data.ok === "boolean"
        && Object.prototype.hasOwnProperty.call(data, "data")) {
      const errorObj = data.error;
      if (data.ok === false) {
        const code = typeof errorObj === "string" ? errorObj : (errorObj && errorObj.code) || "request_failed";
        const message = (errorObj && errorObj.message) || "请求失败";
        throw new ApiError(message, response.status, code);
      }
      const flat = Object.assign({}, data.data || {});
      flat.ok = true;
      return flat;
    }

    if (!response.ok) {
      const errorObj = data && data.error;
      const message = (data && data.message)
        || (errorObj && errorObj.message)
        || (typeof errorObj === "string" ? errorObj : "")
        || "请求失败（HTTP " + response.status + "）";
      const code = typeof errorObj === "string" ? errorObj : ((errorObj && errorObj.code) || "");
      throw new ApiError(message, response.status, code);
    }
    return data;
  }

  async function login(username, password, remember) {
    const data = await request("/api/auth/login", {
      method: "POST",
      auth: false,
      handleUnauthorized: false,
      body: {
        username: String(username || "").trim(),
        password: String(password || ""),
        remember: !!remember,
      },
    });
    if (!data || !data.token || !data.user) {
      throw new ApiError("服务器返回的登录数据异常", 500, "bad_response");
    }
    setSession(data.token, data.user, !!remember);
    return data;
  }

  async function me(options) {
    const opts = options || {};
    const data = await request("/api/auth/me", {
      handleUnauthorized: opts.handleUnauthorized !== false,
    });
    if (!data || !data.user) throw new ApiError("服务器返回的用户数据异常", 500, "bad_response");
    const box = isRemembered() ? localStore() : sessionStore();
    safeSet(box, USER_KEY, JSON.stringify(data.user));
    return data.user;
  }

  async function logout() {
    try {
      if (getToken()) {
        await request("/api/auth/logout", { method: "POST", handleUnauthorized: false });
      }
    } catch (err) {
      // 网络失败或 token 已失效都允许退出：本地会话必须清掉
    } finally {
      clearSession();
    }
  }

  async function requireAuth() {
    // 没有本地 token 也先问一次服务端：HttpOnly Cookie 可能是有效的（记住登录）
    try {
      return await me({ handleUnauthorized: false });
    } catch (err) {
      if (err instanceof ApiError && err.status === 401) {
        clearSession();
        redirectToLogin("index.html");
      }
      throw err;
    }
  }

  const api = {
    ApiError,
    NEXT_PAGES,
    getToken,
    getUser,
    setSession,
    clearSession,
    request,
    login,
    register: (payload) =>
      request("/api/auth/register", {
        method: "POST",
        auth: false,
        handleUnauthorized: false,
        body: payload,
      }),
    availableStudents: () => request("/api/auth/students", { auth: false }),
    me,
    logout,
    requireAuth,
    redirectToLogin,
    onUnauthorized,
    health: () => request("/api/health", { auth: false }),
    report: () => request("/api/report"),
    sessions: (limit) => request("/api/report/sessions?limit=" + encodeURIComponent(limit || 30)),
    students: (limit) => request("/api/report/students?limit=" + encodeURIComponent(limit || 28)),
  };

  window.OV = window.OV || {};
  window.OV.api = api;
})();
