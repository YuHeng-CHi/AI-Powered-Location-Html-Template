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

  /* ---------------- 基础工具（实现在 features/admin/util.js） ---------------- */
  const {
    $, $$, esc, fmtTime, fmtUptime, fmtBytes,
    toast, showAlert, hideAlert, errorText, req, download,
    modal, openModal, closeModal, readModal, submitModal, confirmDialog,
  } = window.OVAdminUtils;

  /* ---------------- 弹窗表单（实现在 features/admin/util.js） ---------------- */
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
    students: () => records.loadStudents(),
    sessions: () => records.loadSessions(),
    attendance: loadAttendanceSessions,
    wps: function () {
      // 进入 WPS 视图时同时加载表单列表与暂存池（否则暂存区一直停在「加载中」）
      return Promise.all([wps.loadWpsForms(), wps.loadStaging()]).catch(function () {});
    },
    users: () => system.loadUsers(),
    io: function () { /* 纯静态表单 */ },
    database: () => diag.loadDatabase(),
    logs: () => diag.startLogPolling(),
    audit: () => diag.loadAudit(),
    settings: () => system.loadSettings(),
  };

  let logTimer = null;

  function switchView(view) {
    if (!VIEW_TITLES[view]) view = "overview";
    if (state.view === "logs" && view !== "logs") diag.stopLogPolling();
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

  /* ---------------- 学生 / 场次（实现在 features/admin/records.js） ---------------- */
  const records = window.OVAdminRecords;
  records.init({ state, $, $$, esc, req, toast, openModal, confirmDialog });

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
    await wps.loadStaging();
  }

  /* ---------------- WPS 表单 / 暂存池（实现在 features/admin/wps.js） ---------------- */
  const wps = window.OVAdminWps;
  wps.init({
    state, $, $$, esc, req, toast, errorText, download, confirmDialog, openModal,
    loadAttendance, loadAttendanceSessions, switchView,
    statusOptions: STATUS_OPTIONS.map(function (key) {
      return { value: key, label: STATUS_LABELS[key] || key };
    }),
    statusLabels: STATUS_LABELS,
  });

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

  /* ---------------- 用户 / 设置 / 导入（实现在 features/admin/system.js） ---------------- */
  const system = window.OVAdminSystem;
  system.init({ state, $, $$, esc, fmtTime, fmtBytes, req, toast, errorText, openModal, confirmDialog, roleLabels: ROLE_LABELS });

  /* ---------------- 审计 / 数据库 / 日志（实现在 features/admin/diagnostics.js） ---------------- */
  const diag = window.OVAdminDiag;
  diag.init({ state, $, $$, esc, fmtTime, req, toast, errorText });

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
            if (target === "students") records.openStudentModal(null);
            if (target === "sessions") records.openSessionModal(null);
          }, 260);
        }
      });
    });

    $("btnOvRefresh").addEventListener("click", () => {
      Promise.resolve(loadOverview()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnOvBackup").addEventListener("click", system.backupDatabase);

    // 学生
    $("btnNewStudent").addEventListener("click", () => records.openStudentModal(null));
    $("btnStudentSearch").addEventListener("click", () => {
      Promise.resolve(records.loadStudents()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnStudentReset").addEventListener("click", () => {
      $("studentSearch").value = "";
      Promise.resolve(records.loadStudents("")).catch((err) => toast(errorText(err), "err"));
    });
    $("studentSearch").addEventListener("keydown", (event) => {
      if (event.key === "Enter") {
        event.preventDefault();
        Promise.resolve(records.loadStudents()).catch((err) => toast(errorText(err), "err"));
      }
    });
    $("studentRows").addEventListener("click", (event) => {
      const editId = event.target.getAttribute && event.target.getAttribute("data-student-edit");
      const delId = event.target.getAttribute && event.target.getAttribute("data-student-del");
      if (editId) {
        const student = state.students.find((item) => String(item.id) === String(editId));
        if (student) records.openStudentModal(student);
      }
      if (delId) records.deleteStudent(delId);
    });

    // 场次
    $("btnNewSession").addEventListener("click", () => records.openSessionModal(null));
    $("btnSessionRefresh").addEventListener("click", () => {
      Promise.resolve(records.loadSessions()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnSessionPrev").addEventListener("click", () => {
      state.sessionPage.offset = Math.max(0, state.sessionPage.offset - state.sessionPage.limit);
      Promise.resolve(records.loadSessions()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnSessionNext").addEventListener("click", () => {
      state.sessionPage.offset += state.sessionPage.limit;
      Promise.resolve(records.loadSessions()).catch((err) => toast(errorText(err), "err"));
    });
    $("sessionRows").addEventListener("click", (event) => {
      const editId = event.target.getAttribute && event.target.getAttribute("data-session-edit");
      const delId = event.target.getAttribute && event.target.getAttribute("data-session-del");
      const attId = event.target.getAttribute && event.target.getAttribute("data-session-att");
      if (editId) {
        const session = state.sessions.find((item) => String(item.id) === String(editId));
        if (session) records.openSessionModal(session);
      }
      if (delId) records.deleteSession(delId);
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
    wps.bindStaging();
    wps.bindWps();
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
    $("btnNewUser").addEventListener("click", () => { system.openUserModal(null); });
    $("userRows").addEventListener("click", (event) => {
      const editId = event.target.getAttribute && event.target.getAttribute("data-user-edit");
      const pwdId = event.target.getAttribute && event.target.getAttribute("data-user-pwd");
      const delId = event.target.getAttribute && event.target.getAttribute("data-user-del");
      if (editId) {
        const user = state.users.find((item) => String(item.id) === String(editId));
        if (user) system.openUserModal(user);
      }
      if (pwdId) {
        const user = state.users.find((item) => String(item.id) === String(pwdId));
        if (user) system.openPasswordModal(user);
      }
      if (delId) system.deleteUser(delId);
    });

    // 审计
    $("btnAuditRefresh").addEventListener("click", () => {
      Promise.resolve(diag.loadAudit()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnAuditPrev").addEventListener("click", () => {
      state.auditPage.offset = Math.max(0, state.auditPage.offset - state.auditPage.limit);
      Promise.resolve(diag.loadAudit()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnAuditNext").addEventListener("click", () => {
      state.auditPage.offset += state.auditPage.limit;
      Promise.resolve(diag.loadAudit()).catch((err) => toast(errorText(err), "err"));
    });

    // 数据库
    $("btnDbRefresh").addEventListener("click", () => {
      Promise.resolve(diag.loadDatabase()).catch((err) => toast(errorText(err), "err"));
    });
    $("dbTables").addEventListener("click", (event) => {
      const btn = event.target.closest("button[data-table]");
      if (!btn) return;
      Promise.resolve(diag.openTable(btn.dataset.table)).catch((err) => toast(errorText(err), "err"));
    });
    $("btnDbPrev").addEventListener("click", () => {
      state.db.offset = Math.max(0, state.db.offset - state.db.limit);
      Promise.resolve(diag.loadTableRows()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnDbNext").addEventListener("click", () => {
      state.db.offset += state.db.limit;
      Promise.resolve(diag.loadTableRows()).catch((err) => toast(errorText(err), "err"));
    });
    $("btnRunSql").addEventListener("click", diag.runSql);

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
        diag.pollLogs();
      }
    });

    // 导入导出
    $("studentCsvFile").addEventListener("change", () => system.readFileInto("studentCsvFile", "studentCsvText"));
    $("sessionCsvFile").addEventListener("change", () => system.readFileInto("sessionCsvFile", "sessionCsvText"));
    $("btnImportStudents").addEventListener("click", () => system.runImport("students"));
    $("btnImportSessions").addEventListener("click", () => system.runImport("sessions"));
    $("btnBackup").addEventListener("click", system.backupDatabase);
    const exportStudents = $("btnExportStudents");
  if (exportStudents) {
    exportStudents.addEventListener("click", () => {
      download("/api/export/students.csv", "学生出勤汇总");
    });
  }

    $$("[data-download]").forEach((link) => {
      link.addEventListener("click", (event) => {
        event.preventDefault();
        download(link.getAttribute("href"), link.dataset.download + ".csv");
      });
    });

    // 设置
    $("btnSaveSettings").addEventListener("click", system.saveSettings);
    $("btnChangePassword").addEventListener("click", system.changePassword);
    $("btnPurgeTokens").addEventListener("click", system.purgeTokens);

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
    await system.refreshNavCounts();
  }

  document.addEventListener("DOMContentLoaded", () => {
    boot().catch((err) => {
      console.error("[admin] 启动失败", err);
      // 便于自动化排查：把堆栈挂到 window，页面顶部也会提示
      window.__bootError = err && err.stack ? String(err.stack) : String(err);
      showAlert("后台初始化失败：" + errorText(err), true);
    });
  });
})();
