/* ============================================================
   features/admin/diagnostics.js · 运维类视图（操作审计 / 数据库 / 运行日志）
   从 admin.js 拆出。由 admin.js 在启动时调用 init(ctx) 注入依赖：
     ctx = { state, $, $$, esc, fmtTime, req, toast }
   导出到 window.OVAdminDiag，供 admin.js 的 switchView 与事件绑定调用。
   ============================================================ */
(function () {
  "use strict";

  let state, $, $$, esc, fmtTime, req, toast, errorText;
  // 日志轮询定时器（原在 admin.js，拆分后由本模块自持）
  let logTimer = null;

  function init(ctx) {
    state = ctx.state;
    $ = ctx.$;
    $$ = ctx.$$;
    esc = ctx.esc;
    fmtTime = ctx.fmtTime;
    req = ctx.req;
    toast = ctx.toast;
    errorText = ctx.errorText;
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


  window.OVAdminDiag = {
    init,
    loadAudit,
    loadDatabase,
    openTable,
    loadTableRows,
    runSql,
    stopLogPolling,
    startLogPolling,
    pollLogs,
    appendLogEntries,
  };
})();
