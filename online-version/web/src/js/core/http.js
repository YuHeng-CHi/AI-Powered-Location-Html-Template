// ============================================================
// core/http.js · 统一网络层（ES Module）
// 约定后端响应包络：{ ok, data, error, requestId }
// 老接口尚未包络时自动兼容（直接返回原始 JSON）。
// ============================================================

export class ApiError extends Error {
  constructor(message, code, status) {
    super(message);
    this.name = "ApiError";
    this.code = code || "INTERNAL_ERROR";
    this.status = status || 0;
  }
}

async function parse(response) {
  let body = null;
  try {
    body = await response.json();
  } catch (err) {
    body = null;
  }
  return body;
}

/**
 * 发请求并解包。
 * @param {string} base 站点根（通常留空，同源请求）
 * @param {string} path 以 / 开头的路径
 * @param {object} options { method, body, token, signal }
 */
export async function request(path, options = {}) {
  const headers = Object.assign({ Accept: "application/json" }, options.headers || {});
  if (options.token) headers.Authorization = "Bearer " + options.token;
  let body;
  if (options.body !== undefined && options.body !== null) {
    headers["Content-Type"] = "application/json; charset=utf-8";
    body = JSON.stringify(options.body);
  }
  const response = await fetch(path, {
    method: options.method || "GET",
    headers,
    body,
    credentials: "same-origin",
    signal: options.signal,
    cache: "no-store",
  });
  const payload = await parse(response);

  // 新协议：{ ok, data, error }
  if (payload && typeof payload.ok === "boolean") {
    if (!payload.ok) {
      const error = payload.error || {};
      throw new ApiError(error.message || "请求失败", error.code, response.status);
    }
    return payload.data;
  }
  // 老协议兼容：直接返回 JSON
  if (!response.ok) {
    throw new ApiError((payload && payload.message) || "请求失败（HTTP " + response.status + "）",
      payload && payload.error, response.status);
  }
  return payload;
}
