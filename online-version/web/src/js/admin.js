/* ============================================================
   admin.js · 后台管理控制台
   依赖 api.js（window.OV.api）：登录态、请求封装、401 处理
   所有写操作都走服务端接口，浏览器不直接持有数据副本
   ============================================================ */
(function () {
  "use strict";

  const api = (window.OV && window.OV.api) || null;

  const ROLE_LABELS = { admin: "管理员", student: "学生" };
  // 下拉只提供四态；late/early 保留在标签表里用于显示历史数据
  const STATUS_OPTIONS = ["present", "leave", "special", "absent"];

  const STATUS_LABELS = {
    present: "已到",
    late: "迟到",
    early: "早退",
    absent: "缺勤",
    leave: "请假",
    special: "特殊情况",
  };

  const state = {
    view: "overview",
    me: null,
    students: [],
    sessions: [],
    users: [],
    sessionPage: { limit: 20, offset: 0, total: 0 },
    auditPage: { limit: 20, offset: 0, total: 0 },
    db: { tables: [], current: null, limit: 50, offset: 0, total: 0 },
    attendance: { sessionId: null, records: [], session: null, dirty: false },
    staging: [],
    wps: null,
    wpsForms: [],
    logs: { lastSequence: 0, paused: false, entries: [], count: 0 },
    settings: {},
    loaded: {},
  };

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

  /* ---------------- 导航 ---------------- */
  const VIEW_TITLES = {
    overview: "总览",
    students: "学生名单",
    sessions: "考勤场次",
    wps: "WPS 表单",
    attendance: "考勤录入",
    users: "后台用户",
    io: "导入导出",
    database: "数据库",
    logs: "运行日志",
    audit: "操作审计",
    settings: "系统设置",
  };

  // 信息架构（v2.3 简化）：10 个视图收进 3 个分组
  const VIEW_GROUPS = {
    records: { label: "签到记录", views: ["sessions", "attendance"] },
    system: { label: "系统", views: ["users", "io", "database", "logs", "audit", "settings"] },
  };

  function groupOf(view) {
    return Object.keys(VIEW_GROUPS).find((key) => VIEW_GROUPS[key].views.includes(view)) || "";
  }

  const VIEW_LOADERS = {
    overview: loadOverview,
    students: loadStudents,
    sessions: loadSessions,
    attendance: loadAttendanceSessions,
    wps: loadWpsForms,
    users: loadUsers,
    io: function () { /* 纯静态表单 */ },
    database: loadDatabase,
    logs: startLogPolling,
    audit: loadAudit,
    settings: loadSettings,
  };

  let logTimer = null;

  function switchView(view) {
    if (!VIEW_TITLES[view]) view = "overview";
    if (state.view === "logs" && view !== "logs") stopLogPolling();
    state.view = view;

    const group = groupOf(view);
    $$("#nav button").forEach((btn) => {
      const active = btn.dataset.view
        ? btn.dataset.view === view
        : btn.dataset.group === group;
      btn.classList.toggle("active", active);
    });
    renderSubnav(group, view);
    Object.keys(VIEW_TITLES).forEach((key) => {
      const section = $("view-" + key);
      if (section) section.classList.toggle("hidden", key !== view);
    });
    document.title = VIEW_TITLES[view] + " · 后台管理";

    const loader = VIEW_LOADERS[view];
    if (loader && !state.loaded[view]) {
      state.loaded[view] = true;
      Promise.resolve(loader()).catch((err) => {
        state.loaded[view] = false;
        showAlert("加载失败：" + errorText(err), true);
      });
    }
  }

  function renderSubnav(group, view) {
    const bar = $("subnav");
    if (!bar) return;
    if (!group) {
      bar.style.display = "none";
      bar.innerHTML = "";
      return;
    }
    const views = VIEW_GROUPS[group].views;
    bar.style.display = "flex";
    bar.innerHTML = views
      .map((key) =>
        '<button type="button" class="btn btn-sm ' +
        (key === view ? "btn-primary" : "btn-ghost") +
        '" data-subview="' + key + '">' + esc(VIEW_TITLES[key]) + "</button>")
      .join("");
  }

  /* ---------------- 总览 ---------------- */
  async function loadOverview() {
    const data = await req("/api/admin/overview");
    const ov = data.overview || {};
    const service = data.service || {};
    state.settings = data.settings || {};

    $("navStudents").textContent = ov.students ?? "—";
    $("navSessions").textContent = ov.sessions ?? "—";
    $("navUsers").textContent = ov.users ?? "—";

    const stats = [
      { k: "学生人数", v: ov.students ?? 0, s: "在册学生", cls: "" },
      { k: "考勤场次", v: ov.sessions ?? 0, s: "已记录场次", cls: "blue" },
      { k: "考勤记录", v: ov.attendanceRecords ?? 0, s: "明细条数", cls: "gold" },
      { k: "后台用户", v: ov.users ?? 0, s: "可登录账号", cls: "" },
      { k: "操作审计", v: ov.auditEntries ?? 0, s: "条留痕", cls: "red" },
    ];
    $("ovStats").innerHTML = stats
      .map((item) =>
        '<div class="stat ' + item.cls + '">' +
        '<div class="k">' + esc(item.k) + "</div>" +
        '<div class="v">' + esc(item.v) + "</div>" +
        '<div class="s">' + esc(item.s) + "</div></div>")
      .join("");

    const latest = ov.latestSession;
    $("ovLatest").innerHTML = latest
      ? '<div class="k">日期</div><div class="v">' + esc(latest.date) + "</div>" +
        '<div class="k">课程</div><div class="v">' + esc(latest.course) + "</div>" +
        '<div class="k">到场</div><div class="v">' + esc(latest.present) + " / " + esc(latest.total) + " 人</div>" +
        '<div class="k">出勤率</div><div class="v">' + esc(latest.rate) + "%</div>"
      : '<div class="k">暂无</div><div class="v">还没有任何场次，先去「考勤场次」新建一场</div>';

    $("ovService").innerHTML =
      '<div class="k">服务状态</div><div class="v">' +
      (service.listening
        ? '<span class="badge ok">运行中</span>'
        : '<span class="badge bad">已停止</span>') + "</div>" +
      '<div class="k">监听地址</div><div class="v mono">' +
      esc(service.host || "—") + ":" + esc(service.port || "—") + "</div>" +
      '<div class="k">已运行</div><div class="v">' + esc(fmtUptime(service.uptimeSeconds)) + "</div>" +
      '<div class="k">请求数</div><div class="v">' + esc(service.requests ?? 0) +
      ' 次（错误 ' + esc(service.errors ?? 0) + " 次）</div>" +
      '<div class="k">版本</div><div class="v">' + esc(service.version || "—") + "</div>" +
      '<div class="k">数据库</div><div class="v mono" style="font-size:11px">' +
      esc(ov.dbPath || service.dbPath || "—") + "（" + esc(fmtBytes(ov.dbSize)) + "）</div>";

    $("ovSubtitle").textContent =
      (ov.className || "班级") + " · 共 " + (ov.students ?? 0) + " 名学生 · " +
      (ov.sessions ?? 0) + " 场签到";
    hideAlert();
  }

  /* ---------------- 学生 ---------------- */
  async function loadStudents(keyword) {
    const q = keyword === undefined ? ($("studentSearch").value || "") : keyword;
    const data = await req("/api/admin/students?q=" + encodeURIComponent(q));
    state.students = data.students || [];
    $("studentCount").textContent = "共 " + state.students.length + " 名学生";

    const rows = $("studentRows");
    if (!state.students.length) {
      rows.innerHTML = '<tr><td class="empty" colspan="3">没有匹配的学生</td></tr>';
      return;
    }
    rows.innerHTML = state.students
      .map((student) =>
        "<tr>" +
        '<td class="mono">' + esc(student.studentNo) + "</td>" +
        "<td>" + esc(student.name) + "</td>" +
        '<td class="actions">' +
        '<button type="button" class="btn-link" data-student-edit="' + esc(student.id) + '">编辑</button>' +
        '<button type="button" class="btn-link danger" data-student-del="' + esc(student.id) + '">删除</button>' +
        "</td></tr>")
      .join("");
  }

  function openStudentModal(student) {
    const editing = !!student;
    openModal({
      title: editing ? "编辑学生" : "新增学生",
      sub: editing ? "修改学号或姓名" : "学号唯一，用于考勤明细关联",
      okText: editing ? "保存" : "新增",
      fields: [
        { name: "studentNo", label: "学号", value: editing ? student.studentNo : "", required: true, placeholder: "例如 2024010101" },
        { name: "name", label: "姓名", value: editing ? student.name : "", required: true, placeholder: "例如 张三" },
      ],
      onSubmit: async (values) => {
        if (!values.studentNo.trim() || !values.name.trim())
          throw new Error("学号和姓名都不能为空");
        if (editing) {
          await req("/api/admin/students/" + student.id, {
            method: "PATCH",
            body: { studentNo: values.studentNo.trim(), name: values.name.trim() },
          });
          toast("已保存", "ok");
        } else {
          await req("/api/admin/students", {
            method: "POST",
            body: { studentNo: values.studentNo.trim(), name: values.name.trim() },
          });
          toast("已新增", "ok");
        }
        await loadStudents();
      },
    });
  }

  async function deleteStudent(id) {
    const student = state.students.find((item) => String(item.id) === String(id));
    confirmDialog(
      "删除学生",
      "确定删除「" + (student ? student.name : id) + "」吗？该学生的考勤与座位记录会一并删除，且不可恢复。",
      async () => {
        await req("/api/admin/students/" + id, { method: "DELETE" });
        toast("已删除", "ok");
        await loadStudents();
      });
  }

  /* ---------------- 场次 ---------------- */
  async function loadSessions() {
    const page = state.sessionPage;
    const data = await req("/api/admin/sessions?limit=" + page.limit + "&offset=" + page.offset);
    state.sessions = data.sessions || [];
    page.total = data.total || 0;
    $("sessionCount").textContent =
      "共 " + page.total + " 场 · 当前 " + (page.offset + 1) + "-" +
      Math.min(page.offset + page.limit, page.total);
    $("btnSessionPrev").disabled = page.offset <= 0;
    $("btnSessionNext").disabled = page.offset + page.limit >= page.total;

    const rows = $("sessionRows");
    if (!state.sessions.length) {
      rows.innerHTML = '<tr><td class="empty" colspan="8">还没有场次，点右上角「新建场次」</td></tr>';
      return;
    }
    rows.innerHTML = state.sessions
      .map((session) => {
        const badge = session.rate >= 90 ? "ok" : session.rate >= 65 ? "warn" : "bad";
        return "<tr>" +
          '<td class="mono">' + esc(session.date) + "</td>" +
          "<td>" + esc(session.course) + "</td>" +
          '<td class="num">' + esc(session.total) + "</td>" +
          '<td class="num">' + esc(session.present) + "</td>" +
          '<td class="num">' + esc(session.late) + "</td>" +
          '<td class="num">' + esc(session.leave) + "</td>" +
          '<td class="num"><span class="badge ' + badge + '">' + esc(session.rate) + "%</span></td>" +
          '<td class="actions">' +
          '<button type="button" class="btn-link" data-session-att="' + esc(session.id) + '">考勤</button>' +
          '<button type="button" class="btn-link" data-session-edit="' + esc(session.id) + '">编辑</button>' +
          '<button type="button" class="btn-link danger" data-session-del="' + esc(session.id) + '">删除</button>' +
          "</td></tr>";
      })
      .join("");
  }

  function todayIso() {
    const now = new Date();
    const m = String(now.getMonth() + 1).padStart(2, "0");
    const d = String(now.getDate()).padStart(2, "0");
    return now.getFullYear() + "-" + m + "-" + d;
  }

  function openSessionModal(session) {
    const editing = !!session;
    openModal({
      title: editing ? "编辑场次" : "新建场次",
      sub: editing
        ? "统计数字由考勤明细自动计算，这里只改日期、课程与说明"
        : "新建后按当前名单默认全勤，随后到「考勤录入」逐人调整",
      okText: editing ? "保存" : "新建",
      fields: [
        { name: "date", label: "日期", type: "date", required: true, value: editing ? session.date : todayIso() },
        {
          name: "course",
          label: "课程",
          required: true,
          value: editing ? session.course : (state.settings["class.course"] || ""),
          placeholder: "例如 线性代数",
        },
        { name: "avgTime", label: "签到时间说明", value: editing ? session.avgTime : "", placeholder: "例如 07:52" },
        editing
          ? { name: "realtime", label: "标记为实时接龙场次", type: "select", value: session.realtime ? "1" : "0",
              options: [{ value: "0", label: "否" }, { value: "1", label: "是" }] }
          : null,
      ].filter(Boolean),
      onSubmit: async (values) => {
        const payload = {
          date: values.date,
          course: values.course.trim(),
          avgTime: values.avgTime.trim(),
        };
        if (!payload.course) throw new Error("课程名称不能为空");
        if (editing) {
          payload.realtime = values.realtime === "1";
          await req("/api/admin/sessions/" + session.id, { method: "PATCH", body: payload });
          toast("已保存", "ok");
        } else {
          await req("/api/admin/sessions", { method: "POST", body: payload });
          toast("已新建场次", "ok");
        }
        await loadSessions();
        state.loaded.settings = false;
      },
    });
  }

  function deleteSession(id) {
    const session = state.sessions.find((item) => String(item.id) === String(id));
    confirmDialog(
      "删除场次",
      "确定删除 " + (session ? session.date + " " + session.course : id) + " 这场签到吗？该场考勤明细与座位会一并删除。",
      async () => {
        await req("/api/admin/sessions/" + id, { method: "DELETE" });
        toast("已删除", "ok");
        await loadSessions();
      });
  }

  /* ---------------- 考勤录入 ---------------- */
  async function loadAttendanceSessions() {
    const data = await req("/api/admin/sessions?limit=200&offset=0");
    state.sessions = data.sessions || [];
    const select = $("attSessionSelect");
    if (!state.sessions.length) {
      select.innerHTML = '<option value="">还没有场次，请先新建</option>';
      return;
    }
    const current = state.attendance.sessionId;
    select.innerHTML = state.sessions
      .map((session) =>
        '<option value="' + esc(session.id) + '">' +
        esc(session.date) + " · " + esc(session.course) +
        "（" + esc(session.present) + "/" + esc(session.total) + "）</option>")
      .join("");
    const target = current && state.sessions.some((s) => String(s.id) === String(current))
      ? String(current)
      : String(state.sessions[0].id);
    select.value = target;
    await loadAttendance(target);
    await loadStaging();
  }

  /* ---------------- WPS 表单：多表单管理 ---------------- */
  async function loadWpsForms() {
    const tbody = $("wpsFormRows");
    if (!tbody) return;
    // 定向场次下拉依赖场次列表，没加载过就先拉一次
    if (!state.sessions || !state.sessions.length) {
      try {
        const sessionsData = await req("/api/admin/sessions?limit=200&offset=0");
        state.sessions = sessionsData.sessions || [];
      } catch (err) {
        state.sessions = [];
      }
    }
    let data;
    try {
      data = await req("/api/admin/wps/forms");
    } catch (err) {
      tbody.innerHTML = '<tr><td colspan="6" class="muted">读取失败：' + esc(err.message || err) + "</td></tr>";
      return;
    }
    state.wpsForms = data.items || [];
    const baseInput = $("wpsPublicBase");
    if (baseInput && document.activeElement !== baseInput) baseInput.value = data.publicBase || "";
    if (!state.wpsForms.length) {
      tbody.innerHTML = '<tr><td colspan="6" class="muted">还没有绑定表单，点右上角「+ 绑定新表单」</td></tr>';
      return;
    }
    const sessions = state.sessions || [];
    tbody.innerHTML = state.wpsForms
      .map((form) => {
        const light = form.state === "bound"
          ? '<span class="badge warn" title="已重定向">●</span>'
          : '<span class="badge ok" title="Free">●</span>';
        const targets = '<option value="0"' + (form.targetSessionId ? "" : " selected") + '>Free（不自动归档）</option>' +
          sessions.map((s) => '<option value="' + esc(s.id) + '"' +
            (String(s.id) === String(form.targetSessionId) ? " selected" : "") + ">" +
            esc(s.date) + " · " + esc(s.course) + "</option>").join("");
        const when = form.lastPushAt ? esc(form.lastPushAt.replace("T", " ").slice(5, 16)) : "—";
        return "<tr>" +
          '<td style="font-size:18px">' + light + "</td>" +
          "<td><input class='wps-name' data-id='" + esc(form.id) + "' value='" + esc(form.name) +
            "' style='width:100%;border:1px solid #dbe6f0;border-radius:8px;padding:4px 8px' /></td>" +
          "<td><select class='wps-target' data-id='" + esc(form.id) + "' style='min-width:170px'>" + targets + "</select></td>" +
          "<td>" + esc(form.pending || 0) + "</td>" +
          "<td>" + when + "</td>" +
          "<td>" +
            "<button type='button' class='btn btn-ghost btn-sm' data-save='" + esc(form.id) + "'>保存</button> " +
            "<button type='button' class='btn btn-ghost btn-sm' data-clear='" + esc(form.id) + "'>解除定向</button> " +
            "<button type='button' class='btn btn-ghost btn-sm' data-copy='" + esc(form.bindUrl || ((form.url || form.path) + "?bind_code=")) + "'>地址</button> " +
            "<button type='button' class='btn btn-ghost btn-sm' data-del='" + esc(form.id) + "'>删除</button>" +
          "</td>" +
          "</tr>";
      })
      .join("");
  }

  function formNameOf(id) {
    const form = (state.wpsForms || []).find((f) => String(f.id) === String(id));
    return form ? form.name : "";
  }

  async function saveWpsForm(id) {
    const nameInput = document.querySelector(".wps-name[data-id='" + id + "']");
    const targetSelect = document.querySelector(".wps-target[data-id='" + id + "']");
    try {
      const payload = {
        name: nameInput ? nameInput.value.trim() : formNameOf(id),
        targetSessionId: targetSelect ? Number(targetSelect.value || 0) : 0
      };
      const first = await req("/api/admin/wps/forms/" + id, {
        method: "PATCH",
        body: JSON.stringify(payload)
      });
      if (first && first.needsDecision) {
        const yes = window.confirm(first.message + "\n\n" +
          "点「确定」= 一起输出到该场次；点「取消」= 停止定向（暂存池保留，可去暂存池逐条删除）");
        if (!yes) {
          toast("已取消定向，暂存池原样保留", "warn");
          await loadWpsForms();
          return;
        }
        await req("/api/admin/wps/forms/" + id, {
          method: "PATCH",
          body: JSON.stringify(Object.assign({}, payload, { moveStaging: true }))
        });
        toast("已定向，暂存记录已输出", "ok");
      } else {
        toast("已保存", "ok");
      }
      await loadWpsForms();
      await loadStaging();
    } catch (err) {
      toast("保存失败：" + (err.message || err), "err");
    }
  }

  async function clearWpsTarget(id) {
    try {
      await req("/api/admin/wps/forms/" + id + "/clear-target", { method: "POST" });
      toast("已解除定向（变为 Free）", "ok");
      await loadWpsForms();
    } catch (err) {
      toast("解除失败：" + (err.message || err), "err");
    }
  }

  async function deleteWpsForm(id) {
    if (!window.confirm("删除后该表单的回调令牌立即失效，确定？")) return;
    try {
      await req("/api/admin/wps/forms/" + id, { method: "DELETE" });
      toast("已删除，令牌已失效", "ok");
      await loadWpsForms();
    } catch (err) {
      toast("删除失败：" + (err.message || err), "err");
    }
  }

  async function addWpsForm() {
    const name = window.prompt("给这张表单起个名字（例如 0784班打卡）");
    if (!name || !name.trim()) return;
    let base = (($("wpsPublicBase") || {}).value || "").trim();
    if (!base) {
      const typed = window.prompt("本机公网域名（cpolar 隧道地址，例如 https://xxx.cpolar.cn）\n\n可以先留空，稍后在页面顶部补填");
      base = (typed || "").trim();
    }
    try {
      const data = await req("/api/admin/wps/forms", {
        method: "POST",
        body: JSON.stringify({ name: name.trim(), baseUrl: base })
      });
      const url = data.bindUrl || ((data.url || (location.origin + data.path)) + "?bind_code=");
      await loadWpsForms();
      window.prompt("把下面的地址填到 WPS 表单 → 设置 → 数据推送。\n" +
                    "注意：= 后面补上弹窗里显示的那串数字，再点「校验并绑定」", url);
    } catch (err) {
      toast("新建失败：" + (err.message || err), "err");
    }
  }

  function bindWps() {
    const add = $("btnAddForm");
    if (add) add.addEventListener("click", addWpsForm);
    const saveBase = $("btnSaveBase");
    if (saveBase) saveBase.addEventListener("click", async () => {
      const base = (($("wpsPublicBase") || {}).value || "").trim();
      try {
        await req("/api/admin/wps/public-base", { method: "POST", body: JSON.stringify({ baseUrl: base }) });
        toast("公网域名已保存", "ok");
        await loadWpsForms();
      } catch (err) {
        toast("保存失败：" + (err.message || err), "err");
      }
    });
    const tbody = $("wpsFormRows");
    if (!tbody) return;
    tbody.addEventListener("click", (event) => {
      const save = event.target.closest("[data-save]");
      if (save) return saveWpsForm(save.getAttribute("data-save"));
      const clear = event.target.closest("[data-clear]");
      if (clear) return clearWpsTarget(clear.getAttribute("data-clear"));
      const del = event.target.closest("[data-del]");
      if (del) return deleteWpsForm(del.getAttribute("data-del"));
      const copy = event.target.closest("[data-copy]");
      if (copy) {
        const url = location.origin + copy.getAttribute("data-copy");
        navigator.clipboard.writeText(url).then(
          () => toast("回调地址已复制", "ok"),
          () => window.prompt("复制下面的地址", url)
        );
      }
    });
  }


  /* ---------------- 待归档签到（暂存池） ---------------- */
  async function loadStaging() {
    const body = $("stagingBody");
    if (!body) return;
    const filterEl = $("stagingFormFilter");
    const formId = filterEl ? Number(filterEl.value || 0) : 0;
    let data;
    try {
      data = await req("/api/admin/staging" + (formId > 0 ? "?formId=" + formId : ""));
    } catch (err) {
      body.innerHTML = '<tr><td colspan="5" class="muted">读取失败：' + esc(err.message || err) + "</td></tr>";
      return;
    }
    state.staging = data.items || [];
    if (filterEl && !filterEl.dataset.filled) {
      const forms = state.wpsForms || [];
      filterEl.innerHTML = '<option value="0">全部表单</option>' +
        forms.map((f) => '<option value="' + esc(f.id) + '">' + esc(f.name || ("表单 #" + f.id)) + "</option>").join("");
      filterEl.dataset.filled = "1";
    }
    const pending = state.staging.filter((item) => !item.archivedAt);
    const dot = $("stagingDot");
    if (dot) {
      dot.textContent = pending.length ? "🟡" : "🟢";
      dot.title = pending.length ? "暂存池有待处理记录" : "暂存池为空";
    }
    $("stagingMeta").textContent = pending.length
      ? "共 " + pending.length + " 条待归档，空闲 " + (data.idleMinutes || 30) + " 分钟后自动归档"
      : "暂无待归档记录（WPS 推送会先落到这里）";
    $("btnStagingArchive").disabled = pending.length === 0;

    if (!pending.length) {
      body.innerHTML = '<tr><td colspan="5" class="muted">暂无待归档记录</td></tr>';
      return;
    }
    body.innerHTML = pending
      .map((item) => {
        const when = (item.pushedAt || "").replace("T", " ").slice(5, 16);
        const identified = !!(item.studentNo || item.studentName);
        const who = identified
          ? esc(item.studentName || "—") + " <small>" + esc(item.studentNo) + "</small>"
          : '<span class="badge warn">未识别</span>';
        const claim = identified
          ? '<button type="button" class="btn btn-ghost btn-sm" data-claim="' + esc(item.id) + '">改认领</button>'
          : '<button type="button" class="btn btn-primary btn-sm" data-claim="' + esc(item.id) + '">认领</button>';
        const action = claim +
          ' <button type="button" class="btn btn-primary btn-sm" data-admit="' + esc(item.id) + '">流入考勤</button>' +
          ' <button type="button" class="btn btn-ghost btn-sm" data-delstaging="' + esc(item.id) + '">删除</button>';
        return "<tr>" +
          "<td>" + when + "</td>" +
          "<td>" + esc(item.person || "") + "</td>" +
          "<td>" + who + (item.message ? ' <small class="muted">' + esc(item.message) + "</small>" : "") + "</td>" +
          "<td>" + esc(STATUS_LABELS[item.status] || item.status) + "</td>" +
          "<td>" + action + "</td>" +
          "</tr>";
      })
      .join("");
  }

  async function admitStagingItem(id) {
    const item = (state.staging || []).find((row) => String(row.id) === String(id)) || {};
    const personDefault = item.studentName && item.studentNo
      ? item.studentNo
      : (item.person || "");
    const person = window.prompt("签到人信息（学号或姓名）", personDefault);
    if (!person || !person.trim()) return;
    const statusInput = window.prompt(
      "状态：present=已到 / leave=请假 / special=特殊情况 / absent=缺勤 / late=迟到 / early=早退",
      item.status || "present");
    if (!statusInput) return;
    const status = statusInput.trim();
    const noteDefault = item.note || "";
    const note = window.prompt("备注（可留空）", noteDefault);
    try {
      const data = await req("/api/admin/staging/" + id + "/admit", {
        method: "POST",
        body: JSON.stringify({ person: person.trim(), status: status, note: (note || "").trim() })
      });
      toast("已流入考勤：" + (data.studentName || "") + " " + (data.status || ""), "ok");
      await loadStaging();
      await loadAttendanceSessions();
    } catch (err) {
      toast("流入失败：" + (err.message || err), "err");
    }
  }

  async function deleteStagingItem(id) {
    try {
      await req("/api/admin/staging/" + id, { method: "DELETE" });
      toast("已删除该条", "ok");
      await loadStaging();
    } catch (err) {
      toast("删除失败：" + (err.message || err), "err");
    }
  }

  async function clearStaging() {
    if (!window.confirm("清空暂存池内全部待归档记录？此操作不可恢复。")) return;
    try {
      const data = await req("/api/admin/staging/clear", { method: "POST", body: "{}" });
      toast("已清空 " + (data.removed || 0) + " 条", "ok");
      await loadStaging();
    } catch (err) {
      toast("清空失败：" + (err.message || err), "err");
    }
  }

  async function archiveStaging() {
    const sessionId = state.attendance.sessionId;
    if (!sessionId) {
      toast("请先选择一个场次", "warn");
      return;
    }
    try {
      const result = await req("/api/admin/staging/archive", {
        method: "POST",
        body: JSON.stringify({ sessionId: Number(sessionId) })
      });
      toast("已归档 " + (result.accepted || 0) + " 条", "ok");
      await loadAttendance(sessionId);
      await loadStaging();
    } catch (err) {
      toast("归档失败：" + (err.message || err), "err");
    }
  }

  async function claimStaging(id) {
    const studentNo = window.prompt("输入学号");
    if (!studentNo) return;
    try {
      await req("/api/admin/staging/" + id + "/resolve", {
        method: "POST",
        body: JSON.stringify({ studentNo: studentNo.trim() })
      });
      toast("已认领", "ok");
      await loadStaging();
    } catch (err) {
      toast("认领失败：" + (err.message || err), "err");
    }
  }

  function bindStaging() {
    const subnav = $("subnav");
    if (subnav) {
      subnav.addEventListener("click", (event) => {
        const btn = event.target.closest("[data-subview]");
        if (btn) switchView(btn.getAttribute("data-subview"));
      });
    }
    const refresh = $("btnStagingRefresh");
    if (refresh) refresh.addEventListener("click", () => loadStaging());
    const archive = $("btnStagingArchive");
    if (archive) archive.addEventListener("click", () => archiveStaging());
    const clear = $("btnStagingClear");
    if (clear) clear.addEventListener("click", () => clearStaging());
    const filterEl = $("stagingFormFilter");
    if (filterEl) filterEl.addEventListener("change", () => loadStaging());
    const body = $("stagingBody");
    if (body) {
      body.addEventListener("click", (event) => {
        const btn = event.target.closest("[data-claim]");
        const admit = event.target.closest("[data-admit]");
        if (admit) return admitStagingItem(admit.getAttribute("data-admit"));
        const del = event.target.closest("[data-delstaging]");
        if (del) return deleteStagingItem(del.getAttribute("data-delstaging"));
        if (btn) claimStaging(btn.getAttribute("data-claim"));
      });
    }
  }

  async function loadAttendance(sessionId) {
    if (!sessionId) return;
    const data = await req("/api/admin/sessions/" + sessionId + "/attendance");
    state.attendance.sessionId = sessionId;
    state.attendance.session = data.session;
    state.attendance.records = data.records || [];
    state.attendance.dirty = false;
    $("btnAttSave").disabled = true;
    $("attSessionSelect").value = String(sessionId);
    renderAttendance();
  }

  function renderAttendance() {
    const { session, records } = state.attendance;
    const grid = $("attGrid");
    if (!records.length) {
      grid.innerHTML = '<p class="muted">该场次没有可录入的学生</p>';
      $("attMeta").textContent = "";
      return;
    }
    const counts = {};
    records.forEach((record) => {
      counts[record.status] = (counts[record.status] || 0) + 1;
    });
    const rate = session.total > 0 ? ((session.present / session.total) * 100).toFixed(1) : "0.0";
    $("attMeta").innerHTML =
      (session ? esc(session.date) + " · " + esc(session.course) + " · " : "") +
      "应到 " + records.length + " 人 · " +
      Object.keys(STATUS_LABELS)
        .filter((key) => counts[key])
        .map((key) => STATUS_LABELS[key] + " " + counts[key])
        .join(" · ") +
      ' <span class="badge ok">出勤率 ' + esc(rate) + "%</span>" +
      (state.attendance.dirty ? ' <span class="badge warn">未保存</span>' : "");

    grid.innerHTML = records
      .map((record) => {
        const options = STATUS_OPTIONS
          .map((key) =>
            '<option value="' + key + '"' + (record.status === key ? " selected" : "") + ">" +
            STATUS_LABELS[key] + "</option>")
          .join("");
        return '<div class="att-item" data-status="' + esc(record.status) + '" data-sid="' + esc(record.studentId) + '">' +
          '<span class="nm">' + esc(record.name) +
          "<small>" + esc(record.studentNo) + "</small></span>" +
          '<select aria-label="' + esc(record.name) + ' 的考勤状态">' + options + "</select>" +
          "</div>";
      })
      .join("");
  }

  function markAllAttendance(status) {
    $$("#attGrid select").forEach((select) => {
      select.value = status;
    });
    $$("#attGrid .att-item").forEach((item) => {
      item.dataset.status = status;
    });
    state.attendance.dirty = true;
    refreshAttendanceMeta();
  }

  function refreshAttendanceMeta() {
    const { records } = state.attendance;
    const counts = {};
    $$("#attGrid select").forEach((select) => {
      counts[select.value] = (counts[select.value] || 0) + 1;
    });
    const present = counts.present || 0;
    const rate = records.length ? ((present / records.length) * 100).toFixed(1) : "0.0";
    const session = state.attendance.session || {};
    $("attMeta").innerHTML =
      (session.date ? esc(session.date) + " · " + esc(session.course) + " · " : "") +
      "应到 " + records.length + " 人 · " +
      Object.keys(STATUS_LABELS)
        .filter((key) => counts[key])
        .map((key) => STATUS_LABELS[key] + " " + counts[key])
        .join(" · ") +
      ' <span class="badge ok">出勤率 ' + rate + "%</span>" +
      (state.attendance.dirty ? ' <span class="badge warn">未保存</span>' : "");
  }

  async function saveAttendance() {
    const sessionId = state.attendance.sessionId;
    if (!sessionId) return;
    // 记录 = 学生 + 状态 + 备注（备注用于区分「特殊情况」）
    const records = $("#attGrid .att-item").map((item) => {
      const noteInput = item.querySelector(".att-note");
      return {
        studentId: Number(item.dataset.sid),
        status: item.querySelector("select").value,
        note: noteInput ? noteInput.value.trim() : "",
      };
    });
    if (!records.length) {
      toast("没有可保存的考勤记录", "err");
      return;
    }
    const btn = $("btnAttSave");
    btn.disabled = true;
    btn.innerHTML = '<span class="spinner"></span>';
    try {
      const data = await req("/api/admin/sessions/" + sessionId + "/attendance", {
        method: "PUT",
        body: { records: records },
      });
      state.attendance.session = data.session;
      state.attendance.dirty = false;
      const refreshed = await req("/api/admin/sessions/" + sessionId + "/attendance");
      state.attendance.records = refreshed.records || [];
      renderAttendance();
      await loadAttendanceSessions();
      toast("考勤已保存，场次统计已重算", "ok");
    } catch (err) {
      toast("保存失败：" + errorText(err), "err");
    } finally {
      btn.innerHTML = "保存考勤";
      btn.disabled = !state.attendance.dirty;
    }
  }

  /* ---------------- 用户 ---------------- */
  async function loadUsers() {
    const data = await req("/api/admin/users");
    state.users = data.users || [];
    $("userCount").textContent = "共 " + state.users.length + " 个账号";
    $("navUsers").textContent = state.users.length;

    const rows = $("userRows");
    if (!state.users.length) {
      rows.innerHTML = '<tr><td class="empty" colspan="6">还没有后台用户</td></tr>';
      return;
    }
    rows.innerHTML = state.users
      .map((user) => {
        const badge = user.role === "admin" ? "bad" : user.role === "teacher" ? "info" : "mute";
        return "<tr>" +
          '<td class="mono">' + esc(user.username) + "</td>" +
          "<td>" + esc(user.displayName || "—") + "</td>" +
          '<td><span class="badge ' + badge + '">' + esc(ROLE_LABELS[user.role] || user.role) + "</span></td>" +
          '<td class="muted">' + esc(fmtTime(user.createdAt)) + "</td>" +
          '<td class="muted">' + esc(fmtTime(user.lastLoginAt)) + "</td>" +
          '<td class="actions">' +
          '<button type="button" class="btn-link" data-user-edit="' + esc(user.id) + '">编辑</button>' +
          '<button type="button" class="btn-link" data-user-pwd="' + esc(user.id) + '">重置密码</button>' +
          '<button type="button" class="btn-link danger" data-user-del="' + esc(user.id) + '">删除</button>' +
          "</td></tr>";
      })
      .join("");
  }

  async function openUserModal(user) {
    if (!state.students || !state.students.length) {
      try { await loadStudents(""); } catch (err) { /* 忽略：仅影响绑定下拉 */ }
    }
    const editing = !!user;
    openModal({
      title: editing ? "编辑用户" : "新增用户",
      sub: editing ? "用户名不可修改" : "至少 8 位密码，创建后请告知使用者",
      okText: editing ? "保存" : "创建",
      fields: [
        editing
          ? { name: "username", label: "用户名", value: user.username, type: "text" }
          : { name: "username", label: "用户名", required: true, placeholder: "例如 teacher2" },
        { name: "displayName", label: "显示名", value: editing ? user.displayName : "", placeholder: "例如 王老师" },
        {
          name: "role",
          label: "角色",
          type: "select",
          value: editing ? user.role : "student",
          options: [
            { value: "student", label: "学生（只看自己的报告）" },
            { value: "admin", label: "管理员（可进入后台）" },
          ],
        },
        {
          name: "studentId",
          label: "绑定学生",
          type: "select",
          value: editing && user.studentId ? String(user.studentId) : "",
          options: [{ value: "", label: "不绑定" }].concat(
            (state.students || []).map((s) => ({
              value: String(s.id),
              label: s.studentNo + " · " + s.name,
            }))
          ),
        },
        editing
          ? null
          : { name: "password", label: "初始密码", type: "password", required: true, placeholder: "至少 8 位" },
      ].filter(Boolean),
      onSubmit: async (values) => {
        if (editing) {
          await req("/api/admin/users/" + user.id, {
            method: "PATCH",
            body: {
              displayName: values.displayName.trim(),
              role: values.role,
              studentId: values.studentId ? Number(values.studentId) : 0,
            },
          });
          toast("已保存", "ok");
        } else {
          if (values.password.length < 8) throw new Error("密码至少 8 位");
          await req("/api/admin/users", {
            method: "POST",
            body: {
              username: values.username.trim(),
              displayName: values.displayName.trim(),
              role: values.role,
              studentId: values.studentId ? Number(values.studentId) : 0,
              password: values.password,
            },
          });
          toast("已创建", "ok");
        }
        await loadUsers();
      },
    });
  }

  function openPasswordModal(user) {
    openModal({
      title: "重置密码",
      sub: "为「" + user.username + "」设置新密码，保存后该账号所有登录凭证立即失效",
      okText: "重置密码",
      fields: [
        { name: "password", label: "新密码", type: "password", required: true, placeholder: "至少 8 位" },
        { name: "confirm", label: "确认新密码", type: "password", required: true },
      ],
      onSubmit: async (values) => {
        if (values.password.length < 8) throw new Error("密码至少 8 位");
        if (values.password !== values.confirm) throw new Error("两次输入的密码不一致");
        await req("/api/admin/users/" + user.id + "/password", {
          method: "POST",
          body: { password: values.password },
        });
        toast("密码已重置", "ok");
      },
    });
  }

  function deleteUser(id) {
    const user = state.users.find((item) => String(item.id) === String(id));
    confirmDialog(
      "删除用户",
      "确定删除账号「" + (user ? user.username : id) + "」吗？该账号将无法再登录。",
      async () => {
        await req("/api/admin/users/" + id, { method: "DELETE" });
        toast("已删除", "ok");
        await loadUsers();
      });
  }

  /* ---------------- 审计 ---------------- */
  async function loadAudit() {
    const page = state.auditPage;
    const data = await req("/api/admin/audit?limit=" + page.limit + "&offset=" + page.offset);
    page.total = data.total || 0;
    $("auditCount").textContent = "共 " + page.total + " 条记录";
    $("btnAuditPrev").disabled = page.offset <= 0;
    $("btnAuditNext").disabled = page.offset + page.limit >= page.total;

    const rows = $("auditRows");
    const entries = data.entries || [];
    if (!entries.length) {
      rows.innerHTML = '<tr><td class="empty" colspan="5">还没有操作记录</td></tr>';
      return;
    }
    rows.innerHTML = entries
      .map((entry) =>
        "<tr>" +
        '<td class="mono">' + esc(fmtTime(entry.createdAt)) + "</td>" +
        "<td>" + esc(entry.username || "—") + "</td>" +
        '<td><span class="badge info">' + esc(entry.action) + "</span></td>" +
        "<td>" + esc(entry.detail) + "</td>" +
        '<td class="mono muted">' + esc(entry.ip || "—") + "</td>" +
        "</tr>")
      .join("");
  }

  /* ---------------- 数据库 ---------------- */
  async function loadDatabase() {
    const data = await req("/api/admin/db/tables");
    state.db.tables = data.tables || [];
    const box = $("dbTables");
    if (!state.db.tables.length) {
      box.innerHTML = '<p class="muted">没有数据表</p>';
      return;
    }
    box.innerHTML = state.db.tables
      .map((table) =>
        '<button type="button" data-table="' + esc(table.name) + '">' +
        '<span aria-hidden="true">▤</span>' + esc(table.name) +
        '<span class="n">' + esc(table.rows) + "</span></button>")
      .join("");

    const target = state.db.current &&
      state.db.tables.some((t) => t.name === state.db.current)
      ? state.db.current
      : state.db.tables[0].name;
    await openTable(target);
  }

  async function openTable(name) {
    state.db.current = name;
    state.db.offset = 0;
    $$("#dbTables button").forEach((btn) => {
      btn.classList.toggle("active", btn.dataset.table === name);
    });
    await loadTableRows();
  }

  async function loadTableRows() {
    if (!state.db.current) return;
    const { current, limit, offset } = state.db;
    const data = await req("/api/admin/db/tables/" + encodeURIComponent(current) +
      "?limit=" + limit + "&offset=" + offset);
    state.db.total = data.total || 0;

    $("dbSchema").innerHTML = (data.columns || [])
      .map((column) =>
        '<span class="col"><b>' + esc(column.name) + "</b> " + esc(column.type || "") +
        (column.primaryKey ? ' <span class="pk">PK</span>' : "") +
        (column.notNull ? " NOT NULL" : "") + "</span>")
      .join("");

    const rows = data.rows || [];
    const columns = (data.columns || []).map((column) => column.name);
    $("dbHead").innerHTML = columns.map((name) => "<th>" + esc(name) + "</th>").join("");
    if (!rows.length) {
      $("dbRows").innerHTML = '<tr><td class="empty" colspan="' + Math.max(1, columns.length) + '">这张表还没有数据</td></tr>';
    } else {
      $("dbRows").innerHTML = rows
        .map((row) =>
          "<tr>" + columns.map((name) => {
            const value = row[name];
            const text = value === null || value === undefined ? "—" : String(value);
            const isNum = typeof value === "number";
            return '<td class="' + (isNum ? "num" : "mono") + '" title="' + esc(text) + '">' +
              esc(text.length > 90 ? text.slice(0, 90) + "…" : text) + "</td>";
          }).join("") + "</tr>")
        .join("");
    }

    $("dbCount").textContent =
      "共 " + state.db.total + " 行 · 当前第 " + (offset + 1) + "-" +
      Math.min(offset + limit, state.db.total) + " 行 · " + current;
    $("btnDbPrev").disabled = offset <= 0;
    $("btnDbNext").disabled = offset + limit >= state.db.total;
  }

  async function runSql() {
    const sql = $("sqlInput").value.trim();
    if (!sql) {
      toast("请输入 SQL", "err");
      return;
    }
    const btn = $("btnRunSql");
    btn.disabled = true;
    btn.innerHTML = '<span class="spinner"></span>';
    try {
      const data = await req("/api/admin/db/query", { method: "POST", body: { sql: sql, limit: 200 } });
      const result = data.result || { columns: [], rows: [] };
      $("sqlHead").innerHTML = result.columns.map((name) => "<th>" + esc(name) + "</th>").join("");
      if (!result.rows.length) {
        $("sqlRows").innerHTML = '<tr><td class="empty" colspan="' +
          Math.max(1, result.columns.length) + '">查询没有返回数据</td></tr>';
      } else {
        $("sqlRows").innerHTML = result.rows
          .map((row) =>
            "<tr>" + row.map((cell) => {
              const text = cell === null || cell === undefined ? "—" : String(cell);
              return '<td class="' + (typeof cell === "number" ? "num" : "mono") + '">' +
                esc(text.length > 90 ? text.slice(0, 90) + "…" : text) + "</td>";
            }).join("") + "</tr>")
          .join("");
      }
      $("sqlCount").textContent = "返回 " + result.returned + " 行" +
        (result.truncated ? "（已截断到 200 行）" : "");
    } catch (err) {
      toast("查询失败：" + errorText(err), "err");
    } finally {
      btn.disabled = false;
      btn.textContent = "执行查询";
    }
  }

  /* ---------------- 日志 ---------------- */
  function stopLogPolling() {
    if (logTimer) {
      clearInterval(logTimer);
      logTimer = null;
    }
  }

  function startLogPolling() {
    stopLogPolling();
    if (!state.logs.lastSequence) {
      $("logView").innerHTML = "";
      state.logs.count = 0;
    }
    pollLogs();
    logTimer = setInterval(() => {
      if (!state.logs.paused) pollLogs();
    }, 2000);
  }

  async function pollLogs() {
    if (state.view !== "logs") return;
    try {
      const level = $("logLevel").value;
      const url = "/api/admin/logs?limit=200&level=" + encodeURIComponent(level) +
        (state.logs.lastSequence ? "&after=" + state.logs.lastSequence : "");
      const data = await req(url);
      const entries = data.entries || [];
      if (entries.length) {
        appendLogEntries(entries);
        state.logs.lastSequence = data.lastSequence || state.logs.lastSequence;
      }
      $("logMeta").textContent =
        "已显示 " + state.logs.count + " 行 · 最新序号 " + (data.lastSequence || 0) +
        (data.logFile ? " · " + data.logFile : "");
    } catch (err) {
      stopLogPolling();
      toast("日志拉取失败：" + errorText(err), "err");
    }
  }

  function appendLogEntries(entries) {
    const view = $("logView");
    const filter = ($("logFilter").value || "").trim().toLowerCase();
    const fragment = document.createDocumentFragment();
    entries.forEach((entry) => {
      if (filter) {
        const haystack = (entry.time + " " + entry.level + " " + entry.category + " " + entry.message).toLowerCase();
        if (haystack.indexOf(filter) < 0) return;
      }
      const line = document.createElement("div");
      line.className = "log-line";
      line.innerHTML = '<span class="t">' + esc(entry.time) + "</span>" +
        '<span class="lv ' + esc(entry.level) + '">' + esc(entry.level) + "</span>" +
        '<span class="m">' +
        (entry.category && entry.category !== "default"
          ? '<span class="cat">[' + esc(entry.category) + "]</span> "
          : "") +
        esc(entry.message) + "</span>";
      fragment.appendChild(line);
      state.logs.count += 1;
    });
    view.appendChild(fragment);

    // 控制内存：只保留最近 1500 行
    while (view.childElementCount > 1500) {
      view.removeChild(view.firstElementChild);
    }
    if ($("logAutoScroll").checked) view.scrollTop = view.scrollHeight;
  }

  /* ---------------- 设置 ---------------- */
  async function loadSettings() {
    const data = await req("/api/admin/settings");
    state.settings = data.settings || {};
    $$("[data-setting]").forEach((input) => {
      const key = input.dataset.setting;
      if (state.settings[key] !== undefined) input.value = state.settings[key];
    });
  }

  async function saveSettings() {
    const payload = {};
    $$("[data-setting]").forEach((input) => {
      payload[input.dataset.setting] = input.value;
    });
    const btn = $("btnSaveSettings");
    btn.disabled = true;
    try {
      const data = await req("/api/admin/settings", { method: "PUT", body: payload });
      state.settings = data.settings || payload;
      toast("设置已保存", "ok");
    } catch (err) {
      toast("保存失败：" + errorText(err), "err");
    } finally {
      btn.disabled = false;
    }
  }

  async function changePassword() {
    const oldPassword = $("oldPassword").value;
    const newPassword = $("newPassword").value;
    const confirm = $("confirmPassword").value;
    if (!oldPassword || !newPassword) {
      toast("请填写原密码与新密码", "err");
      return;
    }
    if (newPassword.length < 8) {
      toast("新密码至少 8 位", "err");
      return;
    }
    if (newPassword !== confirm) {
      toast("两次输入的新密码不一致", "err");
      return;
    }
    try {
      await req("/api/auth/password", {
        method: "POST",
        body: { oldPassword: oldPassword, newPassword: newPassword },
      });
      $("oldPassword").value = "";
      $("newPassword").value = "";
      $("confirmPassword").value = "";
      toast("密码已更新，请用新密码重新登录", "ok");
      setTimeout(async () => {
        if (api) await api.logout();
        location.replace("login.html?next=admin.html");
      }, 1400);
    } catch (err) {
      toast("修改失败：" + errorText(err), "err");
    }
  }

  /* ---------------- 导入 / 备份 ---------------- */
  function readFileInto(inputId, textareaId) {
    const input = $(inputId);
    const file = input.files && input.files[0];
    if (!file) return;
    const reader = new FileReader();
    reader.onload = () => {
      $(textareaId).value = String(reader.result || "");
      toast("已读取文件：" + file.name + "，确认后点导入", "ok");
    };
    reader.onerror = () => toast("读取文件失败", "err");
    reader.readAsText(file, "utf-8");
  }

  async function runImport(kind) {
    const isStudent = kind === "students";
    const textarea = isStudent ? $("studentCsvText") : $("sessionCsvText");
    const csv = (textarea.value || "").trim();
    if (!csv) {
      toast("请先选择文件或粘贴 CSV 内容", "err");
      return;
    }
    const btn = isStudent ? $("btnImportStudents") : $("btnImportSessions");
    btn.disabled = true;
    btn.innerHTML = '<span class="spinner"></span>';
    try {
      const data = await req("/api/admin/import/" + kind, { method: "POST", body: { csv: csv } });
      toast("导入完成：新增 " + data.inserted + " 条，更新 " + data.updated + " 条", "ok");
      textarea.value = "";
      state.loaded.students = false;
      state.loaded.sessions = false;
      state.loaded.attendance = false;
      await refreshNavCounts();
    } catch (err) {
      toast("导入失败：" + errorText(err), "err");
    } finally {
      btn.disabled = false;
      btn.textContent = isStudent ? "开始导入学生" : "开始导入场次";
    }
  }

  async function backupDatabase() {
    try {
      const data = await req("/api/admin/backup", { method: "POST", body: {} });
      toast("已备份：" + data.file + "（" + fmtBytes(data.size) + "）", "ok");
    } catch (err) {
      toast("备份失败：" + errorText(err), "err");
    }
  }

  async function purgeTokens() {
    try {
      const data = await req("/api/admin/maintenance/purge-tokens", { method: "POST", body: {} });
      toast("已清理 " + data.removed + " 条过期凭证", "ok");
    } catch (err) {
      toast("清理失败：" + errorText(err), "err");
    }
  }

  async function refreshNavCounts() {
    try {
      const data = await req("/api/admin/overview");
      const ov = data.overview || {};
      $("navStudents").textContent = ov.students ?? "—";
      $("navSessions").textContent = ov.sessions ?? "—";
      $("navUsers").textContent = ov.users ?? "—";
    } catch (err) { /* 侧栏计数失败不影响主流程 */ }
  }

  /* ---------------- 用户信息 / 退出 ---------------- */
  function renderUser(user) {
    if (!user) return;
    const name = user.displayName || user.username || "管理员";
    $("userAvatar").textContent = Array.from(name)[0] || "管";
    $("userName").textContent = name;
    $("userRole").textContent = ROLE_LABELS[user.role] || user.role || "";
  }

  async function logout() {
    try {
      if (api) await api.logout();
    } catch (err) { /* 无论如何都要离开 */ }
    location.replace("login.html");
  }

  /* ---------------- 事件绑定 ---------------- */
  function bindEvents() {
    // 侧边栏分组按钮：跳到该组第一个视图
    const navEl = $("nav");
    if (navEl) {
      navEl.addEventListener("click", (event) => {
        const groupBtn = event.target.closest("[data-group]");
        if (!groupBtn) return;
        const group = VIEW_GROUPS[groupBtn.dataset.group];
        if (group) switchView(group.views[0]);
      });
    }
    $$("#nav button").forEach((btn) => {
      if (btn.dataset.group) btn.addEventListener("click", () => {
        const group = VIEW_GROUPS[btn.dataset.group];
        if (group) switchView(group.views[0]);
      });
      btn.addEventListener("click", () => switchView(btn.dataset.view));
    });

    // 总览快捷入口
    $$("[data-jump]").forEach((btn) => {
      btn.addEventListener("click", () => {
        const target = btn.dataset.jump;
        switchView(target);
        if (btn.dataset.action === "new") {
          setTimeout(() => {
            if (target === "students") openStudentModal(null);
            if (target === "sessions") openSessionModal(null);
          }, 260);
        }
      });
    });

    $("btnOvRefresh").addEventListener("click", () => {
      Promise.resolve(loadOverview()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnOvBackup").addEventListener("click", backupDatabase);

    // 学生
    $("btnNewStudent").addEventListener("click", () => openStudentModal(null));
    $("btnStudentSearch").addEventListener("click", () => {
      Promise.resolve(loadStudents()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnStudentReset").addEventListener("click", () => {
      $("studentSearch").value = "";
      Promise.resolve(loadStudents("")).catch((err) => toast(errorText(err), "err"));
    });
    $("studentSearch").addEventListener("keydown", (event) => {
      if (event.key === "Enter") {
        event.preventDefault();
        Promise.resolve(loadStudents()).catch((err) => toast(errorText(err), "err"));
      }
    });
    $("studentRows").addEventListener("click", (event) => {
      const editId = event.target.getAttribute && event.target.getAttribute("data-student-edit");
      const delId = event.target.getAttribute && event.target.getAttribute("data-student-del");
      if (editId) {
        const student = state.students.find((item) => String(item.id) === String(editId));
        if (student) openStudentModal(student);
      }
      if (delId) deleteStudent(delId);
    });

    // 场次
    $("btnNewSession").addEventListener("click", () => openSessionModal(null));
    $("btnSessionRefresh").addEventListener("click", () => {
      Promise.resolve(loadSessions()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnSessionPrev").addEventListener("click", () => {
      state.sessionPage.offset = Math.max(0, state.sessionPage.offset - state.sessionPage.limit);
      Promise.resolve(loadSessions()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnSessionNext").addEventListener("click", () => {
      state.sessionPage.offset += state.sessionPage.limit;
      Promise.resolve(loadSessions()).catch((err) => toast(errorText(err), "err"));
    });
    $("sessionRows").addEventListener("click", (event) => {
      const editId = event.target.getAttribute && event.target.getAttribute("data-session-edit");
      const delId = event.target.getAttribute && event.target.getAttribute("data-session-del");
      const attId = event.target.getAttribute && event.target.getAttribute("data-session-att");
      if (editId) {
        const session = state.sessions.find((item) => String(item.id) === String(editId));
        if (session) openSessionModal(session);
      }
      if (delId) deleteSession(delId);
      if (attId) {
        state.attendance.sessionId = attId;
        switchView("attendance");
        state.loaded.attendance = true;
        Promise.resolve(loadAttendanceSessions()).catch((err) => toast(errorText(err), "err"));
      }
    });

    // 考勤
    $("attSessionSelect").addEventListener("change", (event) => {
      if (state.attendance.dirty && !window.confirm("当前考勤尚未保存，确定切换场次吗？")) {
        event.target.value = String(state.attendance.sessionId || "");
        return;
      }
      Promise.resolve(loadAttendance(event.target.value)).catch((err) => toast(errorText(err), "err"));
    });
    bindStaging();
    bindWps();
    $("btnAttLoad").addEventListener("click", () => {
      Promise.resolve(loadAttendanceSessions()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnAttSave").addEventListener("click", saveAttendance);
    $("attGrid").addEventListener("change", (event) => {
      const item = event.target.closest(".att-item");
      if (!item) return;
      item.dataset.status = event.target.value;
      state.attendance.dirty = true;
      $("btnAttSave").disabled = false;
      refreshAttendanceMeta();
    });
    $$("[data-mark]").forEach((btn) => {
      btn.addEventListener("click", () => markAllAttendance(btn.dataset.mark));
    });

    // 用户
    $("btnNewUser").addEventListener("click", () => { openUserModal(null); });
    $("userRows").addEventListener("click", (event) => {
      const editId = event.target.getAttribute && event.target.getAttribute("data-user-edit");
      const pwdId = event.target.getAttribute && event.target.getAttribute("data-user-pwd");
      const delId = event.target.getAttribute && event.target.getAttribute("data-user-del");
      if (editId) {
        const user = state.users.find((item) => String(item.id) === String(editId));
        if (user) openUserModal(user);
      }
      if (pwdId) {
        const user = state.users.find((item) => String(item.id) === String(pwdId));
        if (user) openPasswordModal(user);
      }
      if (delId) deleteUser(delId);
    });

    // 审计
    $("btnAuditRefresh").addEventListener("click", () => {
      Promise.resolve(loadAudit()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnAuditPrev").addEventListener("click", () => {
      state.auditPage.offset = Math.max(0, state.auditPage.offset - state.auditPage.limit);
      Promise.resolve(loadAudit()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnAuditNext").addEventListener("click", () => {
      state.auditPage.offset += state.auditPage.limit;
      Promise.resolve(loadAudit()).catch((err) => toast(errorText(err), "err"));
    });

    // 数据库
    $("btnDbRefresh").addEventListener("click", () => {
      Promise.resolve(loadDatabase()).catch((err) => toast(errorText(err), "err"));
    });
    $("dbTables").addEventListener("click", (event) => {
      const btn = event.target.closest("button[data-table]");
      if (!btn) return;
      Promise.resolve(openTable(btn.dataset.table)).catch((err) => toast(errorText(err), "err"));
    });
    $("btnDbPrev").addEventListener("click", () => {
      state.db.offset = Math.max(0, state.db.offset - state.db.limit);
      Promise.resolve(loadTableRows()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnDbNext").addEventListener("click", () => {
      state.db.offset += state.db.limit;
      Promise.resolve(loadTableRows()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnRunSql").addEventListener("click", runSql);

    // 日志
    $("btnLogPause").addEventListener("click", () => {
      state.logs.paused = !state.logs.paused;
      $("btnLogPause").textContent = state.logs.paused ? "继续" : "暂停";
      $("btnLogPause").classList.toggle("btn-primary", state.logs.paused);
    });
    $("btnLogClear").addEventListener("click", () => {
      $("logView").innerHTML = "";
      state.logs.count = 0;
    });
    $("logFilter").addEventListener("keydown", (event) => {
      if (event.key === "Enter") {
        event.preventDefault();
        $("logView").innerHTML = "";
        state.logs.lastSequence = 0;
        state.logs.count = 0;
        pollLogs();
      }
    });

    // 导入导出
    $("studentCsvFile").addEventListener("change", () => readFileInto("studentCsvFile", "studentCsvText"));
    $("sessionCsvFile").addEventListener("change", () => readFileInto("sessionCsvFile", "sessionCsvText"));
    $("btnImportStudents").addEventListener("click", () => runImport("students"));
    $("btnImportSessions").addEventListener("click", () => runImport("sessions"));
    $("btnBackup").addEventListener("click", backupDatabase);
    $$("[data-download]").forEach((link) => {
      link.addEventListener("click", (event) => {
        event.preventDefault();
        download(link.getAttribute("href"), link.dataset.download + ".csv");
      });
    });

    // 设置
    $("btnSaveSettings").addEventListener("click", saveSettings);
    $("btnChangePassword").addEventListener("click", changePassword);
    $("btnPurgeTokens").addEventListener("click", purgeTokens);

    // 退出 / 弹窗
    $("btnLogout").addEventListener("click", logout);
    $("modalCancel").addEventListener("click", closeModal);
    $("modalOk").addEventListener("click", submitModal);
    $("modal").addEventListener("click", (event) => {
      if (event.target === $("modal")) closeModal();
    });
    $("modalForm").addEventListener("submit", (event) => {
      event.preventDefault();
      submitModal();
    });
    $("modalForm").addEventListener("keydown", (event) => {
      if (event.key === "Enter" && event.target.tagName === "INPUT") {
        event.preventDefault();
        submitModal();
      }
    });
    document.addEventListener("keydown", (event) => {
      if (event.key === "Escape" && $("modal").classList.contains("show")) closeModal();
    });
  }

  /* ---------------- 启动 ---------------- */
  async function boot() {
    if (!api) {
      showAlert("前端脚本未正确加载（api.js 缺失），请检查部署文件。", true);
      return;
    }

    let user = null;
    try {
      user = await api.me({ handleUnauthorized: false });
    } catch (err) {
      if (err && err.status === 401) {
        location.replace("login.html?next=admin.html");
        return;
      }
      showAlert("无法连接服务器：" + errorText(err) + "。请确认后端已启动。", true);
      return;
    }

    state.me = user;
    renderUser(user);

    if (user.role !== "admin") {
      showAlert("当前账号（" + (ROLE_LABELS[user.role] || user.role) +
        "）没有后台管理权限。请使用管理员账号登录，或返回前台报告页。", true);
      $$("#nav button").forEach((btn) => (btn.disabled = true));
      $("userName").textContent = user.displayName || user.username;
      setTimeout(() => location.replace("index.html"), 2600);
      return;
    }

    bindEvents();
    switchView("overview");
    await refreshNavCounts();
  }

  document.addEventListener("DOMContentLoaded", () => {
    boot().catch((err) => {
      console.error("[admin] 启动失败", err);
      showAlert("后台初始化失败：" + errorText(err), true);
    });
  });
})();
