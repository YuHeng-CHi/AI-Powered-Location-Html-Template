// ============================================================
// app/services.h
// 职责：应用装配：启动参数、依赖注入、生命周期
// ============================================================
#pragma once

// ============================================================
// Services：业务服务集合 + ApiContext 装配。
// headless（main.cpp）与桌面控制台（ui/service_controller）都从这里取，
// 保证两条入口用的是同一套服务与同一份依赖。
// ============================================================

#include "api/api_context.h"

#include <memory>

namespace ov {

class Database;
class Repository;
class ReportService;
class CheckinService;
class IntegrationService;
class StagingService;

namespace app {

class Services
{
public:
    Services(Database &database, Repository &repository);
    ~Services();

    Services(const Services &) = delete;
    Services &operator=(const Services &) = delete;

    /// 数据库/仓库重建后调用（桌面控制台关闭再打开数据库时）。
    void rebind(Database &database, Repository &repository);

    ApiContext &context() { return m_context; }
    ReportService &report() { return *m_report; }
    CheckinService &checkin() { return *m_checkin; }
    IntegrationService &integrations() { return *m_integrations; }
    StagingService &staging() { return *m_staging; }

private:
    std::shared_ptr<auth::SessionManager> m_sessions;
    std::unique_ptr<IntegrationService> m_integrations;
    std::unique_ptr<CheckinService> m_checkin;
    std::unique_ptr<ReportService> m_report;
    std::unique_ptr<StagingService> m_staging;
    ApiContext m_context;
};

} // namespace app
} // namespace ov
