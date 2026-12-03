/* ============================================================
   features/admin/records.js · 学生名单 + 考勤场次（增删改查弹窗）
   从 admin.js 拆出（行为不变）。init(ctx) 注入：
     ctx = { state, $, $$, esc, req, toast, openModal, confirmDialog }
   导出到 window.OVAdminRecords。
   ============================================================ */
(function () {
  "use strict";

  let state, $, $$, esc, req, toast, openModal, confirmDialog;

  function init(ctx) {
    state = ctx.state;
    $ = ctx.$;
    $$ = ctx.$$;
    esc = ctx.esc;
    req = ctx.req;
    toast = ctx.toast;
    openModal = ctx.openModal;
    confirmDialog = ctx.confirmDialog;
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


  window.OVAdminRecords = {
    init,
    loadStudents,
    openStudentModal,
    deleteStudent,
    loadSessions,
    todayIso,
    openSessionModal,
    deleteSession,
  };
})();
