/* ============================================================
   features/admin/util.js · 后台控制台基础工具（全局命名空间 OVAdminUtils）
   从 admin.js 拆出：DOM 取值、转义、时间/容量格式化、toast、请求封装、下载。
   依赖 api.js（window.OV.api）提供登录态与请求能力。
   ============================================================ */
(function () {
  "use strict";

  const api = (window.OV && window.OV.api) || null;

  /* ---------------- 基础工具 ---------------- */
  const $ = (id) => document.getElementById(id);
  const $$ = (sel, root) => Array.from((root || document).querySelectorAll(sel));

  function esc(value) {
    return String(value === undefined || value === null ? "" : value)
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;")
      .replace(/'/g, "&#39;");
  }

  function fmtTime(text) {
    if (!text) return "—";
    return String(text).replace("T", " ").replace(/([+-]\d{2}:\d{2}|Z)$/, "");
  }

  function fmtUptime(seconds) {
    const s = Math.max(0, Number(seconds) || 0);
    const d = Math.floor(s / 86400);
    const h = Math.floor((s % 86400) / 3600);
    const m = Math.floor((s % 3600) / 60);
    if (d > 0) return d + " 天 " + h + " 小时";
    if (h > 0) return h + " 小时 " + m + " 分";
    if (m > 0) return m + " 分 " + (s % 60) + " 秒";
    return s + " 秒";
  }

  function fmtBytes(bytes) {
    const n = Number(bytes) || 0;
    if (n < 1024) return n + " B";
    if (n < 1024 * 1024) return (n / 1024).toFixed(1) + " KB";
    return (n / 1024 / 1024).toFixed(2) + " MB";
  }

  let toastTimer = null;
  function toast(message, kind) {
    const el = $("toast");
    if (!el) return;
    el.textContent = message;
    el.className = "toast show" + (kind ? " " + kind : "");
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => {
      el.className = "toast" + (kind ? " " + kind : "");
    }, 2800);
  }

  function showAlert(message, isError) {
    const el = $("globalAlert");
    if (!el) return;
    el.className = "alert show" + (isError ? " err" : "");
    el.innerHTML = '<span aria-hidden="true">' + (isError ? "⚠️" : "ℹ️") + "</span><span>" +
      esc(message) + "</span>";
  }

  function hideAlert() {
    const el = $("globalAlert");
    if (!el) return;
    el.className = "alert";
    el.innerHTML = "";
  }

  function errorText(err) {
    if (!err) return "未知错误";
    return err.message || String(err);
  }

  /** 统一请求：401 直接回登录页，其余错误抛给调用方处理。 */
  async function req(path, options) {
    if (!api) throw new Error("API 客户端未加载");
    try {
      return await api.request(path, options);
    } catch (err) {
      if (err && err.status === 401) {
        location.replace("login.html?next=admin.html");
      }
      throw err;
    }
  }

  /** 带鉴权头的文件下载（<a href> 无法携带 token，必须走 fetch + Blob）。 */
  async function download(url, fallbackName) {
    const token = api && api.getToken();
    let response;
    try {
      response = await fetch(url, {
        headers: token ? { Authorization: "Bearer " + token } : {},
        cache: "no-store",
        credentials: "same-origin",
      });
    } catch (err) {
      toast("下载失败：无法连接服务器", "err");
      return;
    }
    if (response.status === 401) {
      location.replace("login.html?next=admin.html");
      return;
    }
    if (!response.ok) {
      let message = "下载失败（HTTP " + response.status + "）";
      try {
        const data = await response.json();
        if (data && data.message) message = data.message;
      } catch (err) { /* 非 JSON 响应 */ }
      toast(message, "err");
      return;
    }

    const blob = await response.blob();
    let name = fallbackName || "download";
    const disposition = response.headers.get("Content-Disposition") || "";
    const utf8 = /filename\*=UTF-8''([^;]+)/i.exec(disposition);
    if (utf8) {
      try { name = decodeURIComponent(utf8[1]); } catch (err) { /* 保留回退名 */ }
    }
    const link = document.createElement("a");
    link.href = URL.createObjectURL(blob);
    link.download = name;
    document.body.appendChild(link);
    link.click();
    link.remove();
    setTimeout(() => URL.revokeObjectURL(link.href), 4000);
    toast("已开始下载：" + name, "ok");
  }

  /* ---------------- 弹窗表单 ---------------- */
  const modal = {
    onSubmit: null,
    busy: false,
  };

  function closeModal() {
    const el = $("modal");
    if (el) el.classList.remove("show");
    modal.onSubmit = null;
    modal.busy = false;
    const ok = $("modalOk");
    if (ok) {
      ok.disabled = false;
      ok.textContent = "确定";
    }
    const form = $("modalForm");
    if (form) form.innerHTML = "";
  }

  /**
   * 打开弹窗。
   * fields: [{ name, label, type, value, placeholder, options, required, span, help }]
   */
  function openModal(config) {
    const box = $("modal");
    const form = $("modalForm");
    $("modalTitle").textContent = config.title || "编辑";
    $("modalSub").textContent = config.sub || "";
    form.innerHTML = "";

    (config.fields || []).forEach((field) => {
      const wrap = document.createElement("div");
      wrap.className = "field";
      if (field.span === "full") wrap.style.gridColumn = "1 / -1";

      if (field.type !== "hidden") {
        const label = document.createElement("label");
        label.setAttribute("for", "fld-" + field.name);
        label.innerHTML = esc(field.label || field.name) +
          (field.required ? '<span class="req">*</span>' : "");
        wrap.appendChild(label);
      }

      let input;
      if (field.type === "select") {
        input = document.createElement("select");
        (field.options || []).forEach((option) => {
          const opt = document.createElement("option");
          opt.value = option.value;
          opt.textContent = option.label;
          input.appendChild(opt);
        });
      } else if (field.type === "textarea") {
        input = document.createElement("textarea");
      } else {
        input = document.createElement("input");
        input.type = field.type || "text";
      }
      input.id = "fld-" + field.name;
      input.name = field.name;
      if (field.placeholder) input.placeholder = field.placeholder;
      if (field.required) input.required = true;
      if (field.type === "password") input.autocomplete = "new-password";
      if (field.value !== undefined && field.value !== null) input.value = field.value;
      wrap.appendChild(input);

      if (field.help) {
        const help = document.createElement("div");
        help.className = "muted";
        help.style.fontSize = "11px";
        help.textContent = field.help;
        wrap.appendChild(help);
      }
      form.appendChild(wrap);
    });

    modal.onSubmit = config.onSubmit || null;
    $("modalOk").textContent = config.okText || "确定";
    $("modalOk").className = "btn " + (config.danger ? "btn-danger" : "btn-primary");
    box.classList.add("show");

    const first = form.querySelector("input, select, textarea");
    if (first) setTimeout(() => first.focus(), 40);
  }

  function readModal() {
    const values = {};
    $$("#modalForm input, #modalForm select, #modalForm textarea").forEach((input) => {
      values[input.name] = input.value;
    });
    return values;
  }

  async function submitModal() {
    if (!modal.onSubmit || modal.busy) return;
    const values = readModal();
    const okBtn = $("modalOk");
    modal.busy = true;
    okBtn.disabled = true;
    const label = okBtn.textContent;
    okBtn.innerHTML = '<span class="spinner"></span>';
    try {
      await modal.onSubmit(values);
      closeModal();
    } catch (err) {
      toast(errorText(err), "err");
      okBtn.disabled = false;
      okBtn.textContent = label;
      modal.busy = false;
    }
  }

  function confirmDialog(title, message, onConfirm, okText) {
    openModal({
      title: title,
      sub: message,
      fields: [],
      okText: okText || "确认删除",
      danger: true,
      onSubmit: onConfirm,
    });
  }

  window.OVAdminUtils = {
    $, $$, esc, fmtTime, fmtUptime, fmtBytes,
    toast, showAlert, hideAlert, errorText, req, download,
    modal, openModal, closeModal, readModal, submitModal, confirmDialog,
  };
})();
