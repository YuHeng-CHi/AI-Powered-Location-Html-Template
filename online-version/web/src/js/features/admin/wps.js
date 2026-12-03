/* ============================================================
   features/admin/wps.js · WPS 表单管理 + 待归档暂存池
   从 admin.js 拆出（行为不变）。由 admin.js 启动时 init(ctx) 注入依赖：
     ctx = { state, $, $$, esc, req, toast, errorText, download,
             confirmDialog, openModal, loadAttendance,
             loadAttendanceSessions, switchView }
   导出到 window.OVAdminWps。
   ============================================================ */
(function () {
  "use strict";

  let state, $, $$, esc, req, toast, errorText, download;
  let confirmDialog, openModal, loadAttendance, loadAttendanceSessions, switchView;
  let statusOptions, statusLabels;

  function init(ctx) {
    state = ctx.state;
    $ = ctx.$;
    $$ = ctx.$$;
    esc = ctx.esc;
    req = ctx.req;
    toast = ctx.toast;
    errorText = ctx.errorText;
    download = ctx.download;
    confirmDialog = ctx.confirmDialog;
    openModal = ctx.openModal;
    loadAttendance = ctx.loadAttendance;
    loadAttendanceSessions = ctx.loadAttendanceSessions;
    switchView = ctx.switchView;
    statusOptions = ctx.statusOptions || [];
    statusLabels = ctx.statusLabels || {};
  }
  /* ---------------- WPS 表单：多表单管理 ---------------- */
  async function loadWpsForms() {
    const tbody = $("wpsFormRows");
    if (!tbody) return;
    // 定向场次下拉依赖场次列表：每次都重新拉一次。
    // 用缓存会出现「控制台里新建/删除了场次，这里下拉还是旧的」的假象（一次轻量请求，值得）。
    try {
      const sessionsData = await req("/api/admin/sessions?limit=200&offset=0");
      state.sessions = sessionsData.sessions || [];
    } catch (err) {
      state.sessions = state.sessions || [];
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
    if (filterEl) {
      // 每次刷新都重建选项：新建/删除表单后筛选列表不会过期
      const forms = state.wpsForms || [];
      const keep = filterEl.value;
      const optionsHtml = '<option value="0">全部表单</option>' +
        forms.map((f) => '<option value="' + esc(f.id) + '">' + esc(f.name || ("表单 #" + f.id)) + "</option>").join("");
      if (filterEl.dataset.filled !== optionsHtml) {
        filterEl.innerHTML = optionsHtml;
        filterEl.dataset.filled = optionsHtml;
        if (Array.prototype.some.call(filterEl.options, (o) => o.value === keep)) filterEl.value = keep;
      }
    }
    const pending = state.staging.filter((item) => !item.archivedAt);
    const dot = $("stagingDot");
    if (dot) {
      dot.textContent = pending.length ? "🟡" : "🟢";
      dot.title = pending.length ? "暂存池有待处理记录" : "暂存池为空";
    }
    $("stagingMeta").textContent = pending.length
      ? "共 " + pending.length + " 条待归档；定向表单空闲 " + (data.idleMinutes || 30) +
        " 分钟后自动归档，无归属记录 " + (data.staleTtlMinutes || 15) + " 分钟后自动清理"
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
          "<td>" + esc(statusLabels[item.status] || item.status) + "</td>" +
          "<td>" + action + "</td>" +
          "</tr>";
      })
      .join("");
  }

  /// 流入场次候选项：优先沿用暂存记录已有的场次，否则按列表顺序
  function sessionOptionsFor(item) {
    const sessions = Array.isArray(state.sessions) ? state.sessions : [];
    return sessions.map(function (session) {
      return { value: String(session.id), label: session.date + " · " + session.course };
    });
  }

  async function admitStagingItem(id) {
    const item = (state.staging || []).find((row) => String(row.id) === String(id)) || {};
    // 预填：已识别就用学号，否则用原始打卡人信息；审核员可改
    const personDefault = item.studentNo || item.person || "";
    openModal({
      title: "流入考勤",
      sub: "确认签到人信息与状态，写入选定的考勤场次",
      okText: "确认流入",
      fields: [
        {
          name: "sessionId", label: "流入场次", type: "select",
          options: sessionOptionsFor(item),
        },
        { name: "person", label: "签到人信息（学号或姓名）", value: personDefault, required: true, span: "full" },
        {
          name: "status", label: "状态", type: "select",
          value: item.status || "present",
          options: statusOptions,
        },
        { name: "note", label: "备注（可留空）", value: item.note || "", span: "full" },
      ],
      onSubmit: async (values) => {
        const data = await req("/api/admin/staging/" + id + "/admit", {
          method: "POST",
          body: {
            person: values.person,
            status: values.status,
            note: values.note || "",
            sessionId: Number(values.sessionId || 0),
          },
        });
        toast("已流入考勤：" + (data.studentName || values.person), "ok");
        await loadStaging();
        if (loadAttendanceSessions) {
          try { await loadAttendanceSessions(); } catch (err) { /* 忽略列表刷新失败 */ }
        }
      },
    });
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
      const accepted = result.accepted || 0;
      const failures = result.failures || [];
      if (failures.length) {
        // 被拒绝的记录留在暂存池（原因已写回记录的 message），这里只提示首条
        toast("已归档 " + accepted + " 条，" + failures.length +
              " 条被拒绝并保留待处理：" + (failures[0].message || failures[0].reason || ""), "warn");
      } else {
        toast("已归档 " + accepted + " 条", "ok");
      }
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

  window.OVAdminWps = {
    init,
    loadWpsForms,
    formNameOf,
    saveWpsForm,
    clearWpsTarget,
    deleteWpsForm,
    addWpsForm,
    bindWps,
    loadStaging,
    admitStagingItem,
    deleteStagingItem,
    clearStaging,
    archiveStaging,
    claimStaging,
    bindStaging,
  };
})();
