// ============================================================
// ports/i_form_provider.h
// 职责：抽象接口（端口）：供上层依赖、便于替换实现
// ============================================================
#pragma once

// ============================================================
// ports/i_form_provider.h · 外部表单来源抽象
// ------------------------------------------------------------
// 目前只接了 WPS 在线表单。以后要接飞书/钉钉/腾讯文档，只要实现
// 这个接口并注册到 IntegrationService，路由层不需要改动。
//
// 设计约定：
//   1. 解析只负责「把外部推送变成统一结构」，不做落库和业务判断
//   2. 绑定流程（返回 bind_code / challenge）由 provider 自己描述
//   3. 字段名匹配尽量放到 provider 内部，业务层只认标准字段
// ============================================================

#include <QJsonObject>
#include <QString>
#include <QVector>

namespace ov::ports {

/// 一条外部表单提交（归一化后）
struct FormSubmission
{
    QString providerId;    ///< wps / feishu / dingtalk ...
    QString externalId;    ///< 外部答卷 id（用于幂等）
    QString formId;        ///< 外部表单 id
    QString formTitle;     ///< 表单标题（方便日志排查）
    QString person;        ///< 打卡人原始文本（姓名或学号）
    QString statusText;    ///< 状态原始文本（"已到" / "备注: 去看演唱会"）
    QString note;          ///< 拆分后的备注
    QJsonObject raw;       ///< 原始报文，留档用
};

/// 表单来源适配器
class IFormProvider
{
public:
    virtual ~IFormProvider() = default;

    /// provider 标识，如 "wps"
    virtual QString id() const = 0;

    /// 判断本次请求是否为表单推送
    virtual bool accepts(const QByteArray &body) const = 0;

    /// 解析推送报文；失败返回 false 并写 error
    virtual bool parse(const QByteArray &body, FormSubmission *out, QString *error) const = 0;

    /// 是否为绑定握手（需要回写 bind_code 这类字段）
    virtual bool isBindRequest(const QByteArray &body) const = 0;

    /// 生成绑定响应体；非绑定请求返回空对象
    virtual QJsonObject bindResponse(const QJsonObject &request) const = 0;
};

} // namespace ov::ports
