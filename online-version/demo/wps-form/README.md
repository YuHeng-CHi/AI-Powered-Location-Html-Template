# WPS 表单签到 Demo

WPS 表单（金山表单）回收 → 导出 CSV → 本脚本逐行推送 → 变成正式签到记录。

> 适用场景：**断网应急**、**事后补录**、或学生不方便打开网页时。
> 日常签到仍建议用扫码（实时、防代签），WPS 表单作为兜底通道。

## 快速开始

```powershell
# 干跑：只解析，不写库
powershell -ExecutionPolicy Bypass -File demo\wps-form\push-to-checkin.ps1 -DryRun

# 真正推送
powershell -ExecutionPolicy Bypass -File demo\wps-form\push-to-checkin.ps1

# 推真实的表单导出文件
powershell -ExecutionPolicy Bypass -File demo\wps-form\push-to-checkin.ps1 -Csv D:\导出\签到-1202.csv
```

脚本会自动：起独立演示后端（`demo/demo.db`）、建/复用今天的演示场次、放开时间窗、把全场置缺勤、逐行推送、最后打印核对数字。

## CSV 格式

直接从 WPS 表单导出即可，列名用中文就行（脚本按表头取列）：

```csv
提交时间,学号,姓名,签到状态,备注
2026-12-02 07:48:12,2024010101,吴逸江,已到,
2026-12-02 08:03:11,2024010103,江昱,迟到,公交晚点
2026-12-02 07:55:02,2024010104,廖怡然,请假,感冒请假
```

| 列 | 必需 | 说明 |
| --- | --- | --- |
| 学号 | ✅ | 用于匹配学生 |
| 姓名 | | 只用于日志展示 |
| 签到状态 | | 见下面映射，缺省按「已到」 |
| 提交时间 / 备注 | | 一起存进事件证据里 |

### 状态词映射

| 表单里写的 | 落库状态 |
| --- | --- |
| 请假 / 病假 / 事假 | `leave` |
| 迟到 | `late` |
| 早退 | `early` |
| 缺勤 / 未到 / 旷课 | `absent` |
| 其他（已到、正常、空） | `present` |

## 幂等：脚本可以随便重跑

每行都会带 `idempotencyKey = wps-<场次日期>-<学号>`：

- 第一次执行 → `[已记录]`
- 再执行一次 → 全部 `[重复跳过]`，不会把数据搞乱

实测：

```
第一次：推送结果：成功 6，重复 0，失败 0
第二次：推送结果：成功 0，重复 6，失败 0
```

## 进阶：接 WPS 开放平台（免手工导出）

现在这条路是「人工导出 CSV」。如果想全自动，WPS 表单支持 webhook 推送提交结果，
你可以写一个 20 行的中转（任何语言都行），收到回调后调用本系统的：

```
POST /api/checkin
Authorization: Bearer <只带 checkin:write 的机器凭证>
Content-Type: application/json

{ "channel": "wps",
  "target": { "sessionId": 31, "student": { "studentNo": "2024010101" } },
  "status": "present",
  "idempotencyKey": "wps-2026-12-02-2024010101",
  "evidence": { "source": "wps-webhook", "formId": "xxx" } }
```

另外系统本身还提供了文档级导入接口（适合整场统计表，不是逐人签到）：

| 接口 | 用途 |
| --- | --- |
| `POST /api/integrations/wps/import` | 导入场次统计表或学生名单（`kind=sessions/students`） |
| `GET /api/integrations/wps/export` | 把报告导出成 WPS 可直接打开的二维表 |

## 注意事项

1. **场次时间窗**：默认时间窗是「平均签到时间 ±30 分钟」，补录历史数据时会返回 422 `out_of_window`。
   脚本里已自动放开；如果连的是真实库并要补历史场次，请用管理员账号 `PATCH` 该场次时间窗，或用 `force: true`（需要 `checkin:force` 权限）。
2. **表单没有防代签能力**：学生可以填别人的学号。这就是为什么它只能做兜底通道——
   正式签到请用扫码（地理围栏 + 一次性口令）。
3. **演示库与真实库**：脚本默认用 `demo/demo.db`；如果要推真实库，请显式传 `-Port` 指向真实服务的端口。
