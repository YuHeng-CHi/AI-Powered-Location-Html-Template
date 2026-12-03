# -*- coding: utf-8 -*-
"""回归验证：WPS 归档失败保留 / 答卷改人撤销旧考勤 / 限流不信任伪造转发头。

用法： python tests/tmp/verify-fixes.py [LAN_IP]
前提：本机已用 build\attendance_server.exe 起了一个临时库的 headless 服务（127.0.0.1:18099）。
"""
import argparse
import json
import sys
import urllib.error
import urllib.request

BASE = "http://127.0.0.1:18099"
LAN_IP = ""
DB_PATH = ""
BASE_LAN = ""
DATE = "2026-12-03"
STUDENT_A = "2024010101"
STUDENT_B = "2024010102"

passed, failed = [], []


def check(name, cond, extra=""):
    (passed if cond else failed).append(name)
    line = ("PASS " if cond else "FAIL ") + name
    if extra and not cond:
        line += "  << " + str(extra)
    print(line)


def call(method, path, body=None, token=None, base=None, headers=None, timeout=15):
    url = (base or BASE) + path
    data = None
    hdrs = {"Accept": "application/json"}
    if body is not None:
        data = json.dumps(body).encode("utf-8")
        hdrs["Content-Type"] = "application/json; charset=utf-8"
    if token:
        hdrs["Authorization"] = "Bearer " + token
    if headers:
        hdrs.update(headers)
    req = urllib.request.Request(url, data=data, headers=hdrs, method=method)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            raw = resp.read().decode("utf-8", "replace")
            return resp.status, (json.loads(raw) if raw else {})
    except urllib.error.HTTPError as exc:
        raw = exc.read().decode("utf-8", "replace")
        try:
            return exc.code, (json.loads(raw) if raw else {})
        except json.JSONDecodeError:
            return exc.code, {"raw": raw}


def payload(resp):
    body = resp[1]
    if isinstance(body, dict) and isinstance(body.get("data"), (dict, list)):
        return body["data"]
    return body


def webhook(path, person, aid, status_text="已到", note=""):
    body = {
        "event": "create_answer",
        "aid": aid,
        "data": [
            {"title": "打卡人信息", "value": person},
            {"title": "你的状态", "value": status_text},
        ],
    }
    if note:
        body["data"].append({"title": "备注", "value": note})
    return call("POST", path, body)


def staging_rows(token):
    resp = call("GET", "/api/admin/staging", token=token)
    return payload(resp).get("items", [])


def attendance(token, session_id):
    resp = call("GET", "/api/admin/sessions/%d/attendance" % session_id, token=token)
    return {row.get("studentNo"): row for row in payload(resp).get("records", [])}


def ensure_webhook_token():
    """老版本全局令牌为空时 webhook 直接 501，这里直接在库里补一个（等价于后台生成）。"""
    import sqlite3
    conn = sqlite3.connect(DB_PATH)
    conn.execute("INSERT INTO settings (key, value) VALUES ('wps.webhookToken', 'regression-token') "
                 "ON CONFLICT(key) DO UPDATE SET value = excluded.value")
    conn.commit()
    conn.close()


def main():
    ensure_webhook_token()
    health = call("GET", "/api/health")
    check("服务可达 /api/health", health[0] == 200, health)

    login = call("POST", "/api/auth/login", {"username": "admin", "password": "Admin@2026"})
    token = (payload(login) or {}).get("token")
    check("管理员登录", login[0] == 200 and bool(token), login)

    form = payload(call("POST", "/api/admin/wps/forms", {"name": "回归验证表单", "baseUrl": ""}, token=token))
    hook = form.get("path")
    check("新建 WPS 表单并拿到回调路径", bool(hook), form)

    # ---------- 1) 归档被拒绝时不能标记已归档 ----------
    push = webhook(hook, STUDENT_A, "REG-AID-1", note="去看演唱会")
    check("第一次推送落暂存", push[0] == 200 and payload(push).get("staged") is True, push)
    rows = [r for r in staging_rows(token) if r.get("person") == STUDENT_A]
    check("暂存池里能看到该记录", len(rows) == 1, rows)
    row_id = rows[0]["id"] if rows else 0

    created = payload(call("POST", "/api/admin/sessions",
                           {"date": DATE, "course": "回归-临时", "defaultStatus": "absent"}, token=token))
    temp_session = (created or {}).get("session", {}).get("id", 0)
    check("新建临时场次", bool(temp_session), created)
    call("DELETE", "/api/admin/sessions/%d" % temp_session, token=token)

    bad = call("POST", "/api/admin/staging/archive", {"sessionId": temp_session}, token=token)
    bad_data = payload(bad)
    check("归档到已删除场次 => accepted=0", bad[0] == 200 and bad_data.get("accepted") == 0, bad)
    check("归档失败逐条回传原因", bad_data.get("rejected") == 1 and
          (bad_data.get("failures") or [{}])[0].get("reason") == "unknown_session", bad_data)

    rows = [r for r in staging_rows(token) if r.get("id") == row_id]
    check("失败的记录仍在待处理列表", len(rows) == 1 and not rows[0].get("archivedAt"), rows)
    check("失败的记录带上拒绝原因", "归档被拒绝" in (rows[0].get("message") or "") if rows else False,
          rows[0].get("message") if rows else None)

    # ---------- 2) 归档成功 ----------
    created = payload(call("POST", "/api/admin/sessions",
                           {"date": DATE, "course": "回归-正式", "defaultStatus": "absent"}, token=token))
    session_id = (created or {}).get("session", {}).get("id", 0)
    check("新建正式场次", bool(session_id), created)

    good = payload(call("POST", "/api/admin/staging/archive", {"sessionId": session_id}, token=token))
    check("归档成功 accepted=1", good.get("accepted") == 1 and good.get("rejected") == 0, good)
    rows_now = [r for r in staging_rows(token) if r.get("id") == row_id]
    check("成功后记录离开待处理列表", not rows_now, rows_now)
    att = attendance(token, session_id)
    check("学生 A 记为到场", (att.get(STUDENT_A) or {}).get("status") == "present", att.get(STUDENT_A))
    check("学生 B 仍未到", (att.get(STUDENT_B) or {}).get("status") == "absent", att.get(STUDENT_B))
    check("WPS 备注写进考勤明细", (att.get(STUDENT_A) or {}).get("note") == "去看演唱会",
          att.get(STUDENT_A))

    # ---------- 3) 已归档答卷换学生：撤销旧考勤 ----------
    edit = webhook(hook, STUDENT_B, "REG-AID-1", note="去看演唱会")
    check("修改答卷（同一 aid）成功", edit[0] == 200 and payload(edit).get("updated") is True, edit)
    att = attendance(token, session_id)
    check("旧学生 A 的考勤已撤销", (att.get(STUDENT_A) or {}).get("status") == "absent", att.get(STUDENT_A))
    check("新学生 B 记为到场", (att.get(STUDENT_B) or {}).get("status") == "present", att.get(STUDENT_B))
    check("备注跟着换到新学生", (att.get(STUDENT_B) or {}).get("note") == "去看演唱会",
          att.get(STUDENT_B))

    # 只读库核对：撤销要留痕，且同一场次只应有学生 B 的 WPS 考勤
    if DB_PATH:
        import sqlite3
        conn = sqlite3.connect("file:%s?mode=ro" % DB_PATH.replace("\\", "/"), uri=True)
        revoked = conn.execute(
            "SELECT COUNT(*) FROM checkin_events WHERE session_id = ? AND reason = 'answer_reassigned'",
            (session_id,)).fetchone()[0]
        accepted_a = conn.execute(
            "SELECT COUNT(*) FROM checkin_events WHERE session_id = ? AND result = 'accepted' "
            "AND student_id = (SELECT id FROM students WHERE student_no = ?)",
            (session_id, STUDENT_A)).fetchone()[0]
        rows_a = conn.execute(
            "SELECT COUNT(*) FROM attendance_records WHERE session_id = ? "
            "AND student_id = (SELECT id FROM students WHERE student_no = ?)",
            (session_id, STUDENT_A)).fetchone()[0]
        conn.close()
        check("撤销写入了留痕事件", revoked == 1, revoked)
        check("旧学生的考勤行已删除", rows_a == 0, rows_a)
        check("旧学生仍有历史接受事件（审计保留）", accepted_a >= 1, accepted_a)

    # ---------- 4) 其他渠道写的考勤不能被答卷改人删掉 ----------
    foreign_channel_checks(token, hook)

    print()
    print("---- 限流 ----")
    rate_limit_checks()

    print()
    print("通过 %d 项，失败 %d 项" % (len(passed), len(failed)))
    if failed:
        print("失败项：" + "，".join(failed))
        return 1
    return 0


def foreign_channel_checks(token, hook):
    created = payload(call("POST", "/api/admin/sessions",
                           {"date": "2026-12-04", "course": "回归-第三场", "defaultStatus": "absent"},
                           token=token))
    session_id = (created or {}).get("session", {}).get("id", 0)
    check("新建第三场次", bool(session_id), created)

    push = webhook(hook, STUDENT_A, "REG-AID-2")
    check("第三条答卷落暂存", push[0] == 200 and payload(push).get("staged") is True, push)
    arch = payload(call("POST", "/api/admin/staging/archive", {"sessionId": session_id}, token=token))
    check("第三条答卷归档成功", arch.get("accepted") == 1, arch)

    manual = call("POST", "/api/checkin",
                  {"channel": "manual",
                   "target": {"sessionId": session_id, "student": {"studentNo": STUDENT_A}},
                   "status": "late", "force": True}, token=token)
    check("手动补签写入 A=迟到", manual[0] == 200 and
          (payload(manual).get("attendance") or {}).get("status") == "late", manual)

    edit = webhook(hook, STUDENT_B, "REG-AID-2")
    check("改人接口仍返回成功", edit[0] == 200, edit)

    att = attendance(token, session_id)
    check("其他渠道的考勤没有被删除", (att.get(STUDENT_A) or {}).get("status") == "late", att.get(STUDENT_A))
    check("新学生 B 记为到场", (att.get(STUDENT_B) or {}).get("status") == "present", att.get(STUDENT_B))

    if DB_PATH:
        import sqlite3
        conn = sqlite3.connect("file:%s?mode=ro" % DB_PATH.replace("\\", "/"), uri=True)
        row = conn.execute("SELECT message FROM wps_staging WHERE aid = 'REG-AID-2'").fetchone()
        conn.close()
        check("暂存记录注明未撤销原因", bool(row) and "其他渠道" in (row[0] or ""), row)


def rate_limit_checks():
    if not LAN_IP:
        print("SKIP 未提供局域网 IP，跳过直连（非可信对端）限流验证")
        return
    base = BASE_LAN
    codes = []
    for i in range(12):
        code, _ = call("POST", "/api/auth/login",
                       {"username": "probe%02d" % i, "password": "wrong-pass"},
                       base=base,
                       headers={"X-Forwarded-For": "203.0.113.%d" % (i + 1),
                                "X-Real-IP": "203.0.113.%d" % (i + 1)})
        codes.append(code)
    check("直连客户端伪造 XFF 不能换桶（应被限流）", 429 in codes, codes)

    codes = []
    for i in range(12):
        code, _ = call("POST", "/api/auth/login",
                       {"username": "probe2%02d" % i, "password": "wrong-pass"},
                       headers={"X-Forwarded-For": "198.51.100.%d" % (i + 1)})
        codes.append(code)
    check("可信代理转发的真实 IP 各自分桶（不应被限流）", 429 not in codes, codes)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="WPS 归档 / 答卷改人 / 限流回归验证")
    parser.add_argument("--base", default="http://127.0.0.1:18099", help="服务地址")
    parser.add_argument("--lan-ip", default="", help="本机局域网 IP（验证直连伪造转发头）")
    parser.add_argument("--db", default="", help="服务的 SQLite 文件路径（只读核对）")
    args = parser.parse_args()
    BASE = args.base.rstrip("/")
    LAN_IP = args.lan_ip
    DB_PATH = args.db
    BASE_LAN = "http://%s:%s" % (LAN_IP, BASE.rsplit(":", 1)[-1]) if LAN_IP else ""
    sys.exit(main())