/* ============================================================
   features/admin/system.js · 后台用户 / 系统设置 / 导入备份
   从 admin.js 拆出（行为不变）。init(ctx) 注入：
     ctx = { state, $, $$, esc, fmtTime, fmtBytes, req, toast,
             errorText, openModal, confirmDialog }
   导出到 window.OVAdminSystem。
   ============================================================ */
(function () {
  "use strict";

  let state, $, $$, esc, fmtTime, fmtBytes, req, toast, errorText, openModal, confirmDialog;
  let roleLabels;

  function init(ctx) {
    state = ctx.state;
    $ = ctx.$;
    $$ = ctx.$$;
    esc = ctx.esc;
    fmtTime = ctx.fmtTime;
    fmtBytes = ctx.fmtBytes;
    req = ctx.req;
    toast = ctx.toast;
    errorText = ctx.errorText;
    openModal = ctx.openModal;
    confirmDialog = ctx.confirmDialog;
    roleLabels = ctx.roleLabels || {};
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
          '<td><span class="badge ' + badge + '">' + esc(roleLabels[user.role] || user.role) + "</span></td>" +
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
      try { await records.loadStudents(""); } catch (err) { /* 忽略：仅影响绑定下拉 */ }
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


  window.OVAdminSystem = {
    init,
    loadUsers,
    openUserModal,
    openPasswordModal,
    deleteUser,
    loadSettings,
    saveSettings,
    changePassword,
    readFileInto,
    runImport,
    backupDatabase,
    purgeTokens,
    refreshNavCounts,
  };
})();
