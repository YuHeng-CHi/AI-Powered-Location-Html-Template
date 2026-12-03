# -*- coding: utf-8 -*-
"""把「已归档 WPS 暂存记录」里的备注补进考勤明细（只填空备注，不动已有备注）。

用法：
    python tests/backfill-attendance-notes.py <db>            # 只统计，不写库
    python tests/backfill-attendance-notes.py <db> --apply    # 实际写入
"""
import sys
import sqlite3

db = sys.argv[1]
apply_changes = "--apply" in sys.argv

conn = sqlite3.connect(db, timeout=15)

rows = conn.execute("""
SELECT a.session_id,
       a.student_id,
       s.date || ' · ' || s.course AS session_text,
       st.name,
       a.status,
       w.note,
       MAX(w.id) AS newest
FROM wps_staging w
JOIN students st ON st.student_no = w.student_no
JOIN attendance_records a ON a.session_id = w.session_id AND a.student_id = st.id
JOIN checkin_sessions s ON s.id = a.session_id
WHERE COALESCE(w.note, '') <> ''
  AND COALESCE(a.note, '') = ''
  AND w.archived_at <> ''
  AND a.status = w.status
GROUP BY a.session_id, a.student_id
ORDER BY s.date, st.student_no
""").fetchall()

print("待补备注 %d 条：" % len(rows))
for session_id, student_id, session_text, name, status, note, newest in rows:
    print("  #%s %-12s 状态=%-8s 备注=「%s」 (staging #%s)" %
          (session_text, name, status, note, newest))

if not rows:
    print("不需要补")
    conn.close()
    raise SystemExit(0)

if not apply_changes:
    print("\n这是演练；确认无误后加 --apply 写库")
    conn.close()
    raise SystemExit(0)

with conn:
    for session_id, student_id, _, _, _, note, _ in rows:
        conn.execute("UPDATE attendance_records SET note = ? "
                     "WHERE session_id = ? AND student_id = ? "
                     "AND COALESCE(note, '') = ''", (note, session_id, student_id))
print("\n已写入 %d 条备注" % len(rows))
conn.close()