#include "app/sessionservice.h"

void SessionService::recordSession(const SessionAccount &session) {
    if (session.session.isEmpty() || session.account.isEmpty())
        return;
    m_store.recordSession(session);
}
