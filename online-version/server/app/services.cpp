// ============================================================
// app/services.cpp
// 职责：应用装配：启动参数、依赖注入、生命周期
// ============================================================
#include "services.h"

#include "auth/session.h"
#include "db/database.h"
#include "service/checkin_service.h"
#include "service/integration_service.h"
#include "service/staging_service.h"
#include "service/report_service.h"

namespace ov::app {

Services::Services(Database &database, Repository &repository)
    : m_integrations(std::make_unique<IntegrationService>(repository))
    , m_checkin(std::make_unique<CheckinService>(repository, *m_integrations))
    , m_report(std::make_unique<ReportService>(database, repository))
    , m_staging(std::make_unique<StagingService>(repository, *m_checkin))
{
    m_sessions = std::make_shared<auth::SessionManager>(database);
    rebind(database, repository);
}

Services::~Services() = default;

void Services::rebind(Database &database, Repository &repository)
{
    m_context.database = &database;
    m_context.repository = &repository;
    m_context.report = m_report.get();
    m_context.checkin = m_checkin.get();
    m_context.integrations = m_integrations.get();
    m_context.sessions = m_sessions;
    m_context.staging = m_staging.get();
}

} // namespace ov::app
