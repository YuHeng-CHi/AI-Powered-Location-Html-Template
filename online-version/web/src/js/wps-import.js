// ============================================================
// wps-import.js · WPS 表格导入页（从 HTML 内联脚本抽出，便于启用 CSP）
// ============================================================
(function () {
  const $ = (id) => document.getElementById(id);
  const TOKEN_KEY = "ov.token";

  function token() {
    try { return localStorage.getItem(TOKEN_KEY) || sessionStorage.getItem(TOKEN_KEY) || ""; } catch (e) { return ""; }
  }

  async function api(path, options) {
    const opt = options || {};
    const headers = Object.assign({}, opt.headers || {});
    if (token()) headers["Authorization"] = "Bearer " + token();
    if (opt.body) headers["Content-Type"] = "application/json; charset=utf-8";
    const resp = await fetch(path, { method: opt.method || "GET", headers, body: opt.body ? JSON.stringify(opt.body) : undefined });
    if (resp.status === 401) { location.replace("login.html"); throw new Error("未登录"); }
    let data = await resp.json().catch(() => ({}));
    // 协议 v2：{ ok, data } 包络 → 平铺成可直接取字段
    if (data && typeof data === "object" && data.ok === true && data.data && typeof data.data === "object") {
      data = Object.assign({}, data.data, { ok: true });
    }
    if (!resp.ok) {
      const err = data && data.error;
      throw new Error((err && err.message) || data.message || ("请求失败 " + resp.status));
    }
    return data;
  }

  function showAlert(kind, text) {
    const el = $("alert");
    el.className = "alert show " + kind;
    el.textContent = text;
  }
  function clearAlert() { $("alert").className = "alert"; }

  if (!token()) { location.replace("login.html"); return; }

  api("/api/admin/sessions?limit=40").then((data) => {
    const select = $("session");
    const rows = data.sessions || [];
    if (!rows.length) { showAlert("warn", "还没有场次，请先在「考勤场次」里新建一场"); return; }
    for (const s of rows) {
      const opt = document.createElement("option");
      opt.value = s.id;
      opt.textContent = s.date + " · " + s.course + "（应到 " + s.total + "，已到 " + s.present + "）";
      select.appendChild(opt);
    }
  }).catch((e) => showAlert("err", "读取场次失败：" + e.message));

  let hookUrl = "";

  $("genHook").addEventListener("click", async () => {
    clearAlert();
    $("genHook").disabled = true;
    try {
      const data = await api("/api/admin/integrations/wps/webhook", {
        method: "POST",
        body: { rotate: false }
      });
      hookUrl = location.origin + data.path;
      $("hookUrl").textContent = hookUrl;
      $("copyHook").disabled = false;
      showAlert("warn", "把这段地址填到 WPS 表单 → 设置 → 数据推送。令牌已生成，请勿外传。");
    } catch (e) {
      showAlert("err", "生成失败：" + e.message);
    } finally {
      $("genHook").disabled = false;
    }
  });

  $("copyHook").addEventListener("click", async () => {
    if (!hookUrl) return;
    try { await navigator.clipboard.writeText(hookUrl); showAlert("warn", "回调地址已复制"); }
    catch (e) { $("hookUrl").textContent = hookUrl; }
  });

  $("file").addEventListener("change", (ev) => {
    const file = ev.target.files && ev.target.files[0];
    if (!file) return;
    const reader = new FileReader();
    reader.onload = () => { $("csv").value = String(reader.result || ""); };
    reader.readAsText(file, "utf-8");
  });

  $("force").addEventListener("change", () => {
    $("forceHint").style.display = $("force").checked ? "block" : "none";
  });

  $("sample").addEventListener("click", () => {
    const today = new Date().toISOString().slice(0, 10);
    $("csv").value = [
      "提交时间,学号,姓名,签到状态,备注",
      today + " 07:48:12,2024010101,吴逸江,已到,",
      today + " 07:52:30,2024010102,杨铠瑜,已到,",
      today + " 08:03:11,2024010103,江昱,迟到,公交晚点",
      today + " 07:55:02,2024010104,廖怡然,请假,感冒请假",
      today + " 07:51:40,2024010105,孟子棋,已到,"
    ].join("\n");
  });

  $("submit").addEventListener("click", async () => {
    clearAlert();
    const sessionId = Number($("session").value);
    const csv = $("csv").value.trim();
    if (!sessionId) { showAlert("warn", "请先选择要导入的场次"); return; }
    if (!csv) { showAlert("warn", "请粘贴表单数据，或选择 CSV 文件"); return; }

    $("submit").disabled = true;
    $("submit").textContent = "导入中…";
    try {
      const data = await api("/api/integrations/wps/import", {
        method: "POST",
        body: { kind: "checkins", sessionId, csv, force: $("force").checked }
      });
      $("statTotal").textContent = data.total;
      $("statOk").textContent = data.accepted;
      $("statDup").textContent = data.duplicates;
      $("statBad").textContent = data.rejected;
      const body = $("detailBody");
      body.innerHTML = "";
      for (const row of (data.details || [])) {
        const tr = document.createElement("tr");
        const cls = row.outcome === "accepted" ? "ok" : row.outcome === "duplicate" ? "dup" : "bad";
        const label = row.outcome === "accepted" ? "已记录" : row.outcome === "duplicate" ? "重复跳过" : "未通过";
        tr.innerHTML = "<td>" + row.studentNo + "</td><td>" + (row.name || "—") + "</td><td>" + row.status +
          "</td><td><span class=\"tag " + cls + "\">" + label + "</span> " + (row.message || "") + "</td>";
        body.appendChild(tr);
      }
      $("resultCard").classList.remove("hidden");
      if (data.rejected > 0) showAlert("warn", "有 " + data.rejected + " 行未通过，请看下方明细");
    } catch (e) {
      showAlert("err", "导入失败：" + e.message);
    } finally {
      $("submit").disabled = false;
      $("submit").textContent = "开始导入";
    }
  });
})();
