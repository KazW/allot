#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QtConcurrent/QtConcurrentRun>
#include <QMutex>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSemaphore>
#include <QHttpServer>
#include <QHttpServerResponse>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QElapsedTimer>
#include <QTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTest>
#include <QThread>
#include <unistd.h>
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <sstream>
#include <tuple>
#include <utility>

#include "app/attribution.h"
#include "app/budgetservice.h"
#include "app/budgethistory.h"
#include "app/budgetrules.h"
#include "app/calibration.h"
#include "app/notificationservice.h"
#include "app/projectkeys.h"
#include "app/projectnames.h"
#include "app/readingservice.h"
#include "infra/time.h"
#include "setuptext.h"
#include "app/reportservice.h"
#include "app/seatservice.h"
#include "app/sessionservice.h"
#include "app/syncservice.h"
#include "app/weekservice.h"
#include "domain/budgets.h"
#include "domain/contract.h"
#include "domain/week.h"
#include "death.h"
#include "fakes.h"
#include "infra/agy/hook.h"
#include "infra/sqlite/budgetsettings.h"
#include "infra/sqlite/hubstore.h"
#include "infra/http/hubauth.h"
#include "infra/http/hubjson.h"
#include "infra/http/hubpolicy.h"
#include "infra/http/hubserver.h"
#include "infra/http/tokencaps.h"
#include "infra/http/hubkeys.h"
#include "infra/http/hubmetrics.h"
#include "infra/http/oidcverifier.h"
#include "app/fleetreports.h"
#include "app/hubservice.h"
#include "domain/select.h"
#include "app/fleetviewservice.h"
#include "app/pushservice.h"
#include "domain/pools.h"
#include "infra/agy/models.h"
#include "infra/agy/plan.h"
#include "infra/agy/projects.h"
#include "infra/agy/provider.h"
#include "infra/agy/scanner.h"
#include "infra/agy/jsonfile.h"
#include "infra/agy/setup.h"
#include "infra/agy/summaries.h"
#include "infra/chatgpt/scanner.h"
#include "infra/claude/accounts.h"
#include "infra/claude/provider.h"
#include "infra/claude/readings.h"
#include "infra/claude/scanner.h"
#include "infra/plain/filelock.h"
#include "infra/plain/files.h"
#include "infra/plain/isotime.h"
#include "infra/plain/gitorigin.h"
#include "infra/plain/hubwire.h"
#include "infra/plain/json.h"
#include "infra/plain/lines.h"
#include "infra/plain/pushstate.h"
#include "app/relayservice.h"
#include "push/config.h"
#include "headless/cli.h"
#include "headless/config.h"
#include "headless/skills.h"
#include "headless/text.h"
#include "infra/curl/hubclient.h"
#include "infra/http/hubclient.h"
#include "infra/curl/transfer.h"
#include "runtime.headless.h"
#include "runtime.push.h"
#include "infra/claude/setup.h"
#include "infra/config/budgetfile.h"
#include "infra/omarchy/theme.h"
#include "infra/omarchy/translator.h"
#include "infra/claude/plan.h"
#include "infra/sqlite/store.h"
#include "infra/system/zone.h"
#include "infra/config/budgetjson.h"
#include "budgettext.h"
#include "infra/notify/notificationtext.h"
#include "qtjson.h"
#include "rulingtext.h"
#include "qtstd.h"
#include "reportjson.h"
#include "infra/workspace/gitworkspace.h"
#include "mcp/mcpserver.h"
#include "runtime.h"

// The memory checks of hardening.pri must reach the compiler, in every build.
#if !defined(QT_FORCE_ASSERTS) || !defined(_GLIBCXX_ASSERTIONS)
#error "hardening.pri's memory checks are off"
#endif

namespace {
const std::int64_t Hour = 3600LL * 1000;
const std::int64_t Minute = 60LL * 1000;
const std::int64_t Day = 24LL * Hour;
const std::int64_t Week = 7 * Day;
// Reads transcripts into a store the way SyncService does: a cursor from the
// ledger, and every batch committed back to it.
class Scan {
  public:
    Scan(ScanLedger &ledger, const QString &projects)
        : m_ledger(ledger), m_scanner(toStd(projects), Readings::fromLimitMessage) {}
    ScanResult scanAll() {
        UsageCursor cursor{m_ledger.offsets(), m_ledger.projectFolders("claude")};
        return m_scanner.scanAll(cursor, [this](const ScanBatch &found) {
            ScanBatch batch = found;
            batch.provider = "claude";
            return m_ledger.commit(batch);
        });
    }

  private:
    ScanLedger &m_ledger;
    Scanner m_scanner;
};

const ProviderInfo &claudeInfo() {
    static const ProviderInfo info = ClaudeProvider::describe();
    return info;
}
const ProviderInfo
    &Claude =  // NOLINT(bugprone-throwing-static-initialization,cert-err58-cpp): a throw ends the test run anyway
    claudeInfo();

const WindowSpec &claudeWindow(const QString &id) {
    for (const WindowSpec &w : Claude.windows)
        if (w.id == id)
            return w;
    return Claude.windows.front();
}

// A reading without a session or account, so each test names only what it checks.
Reading reading(std::int64_t ts, const QString &window, double percent, std::int64_t resetsAt, const QString &source) {
    Reading r;
    r.ts = ts;
    r.window = toStd(window);
    r.percent = percent;
    r.resetsAt = resetsAt;
    r.source = toStd(source);
    return r;
}

// A status line fires with the plan's numbers of now, before the response
// that prompted it is scanned. Dated by the session's previous response,
// hours back, those numbers put a level the plan had not reached yet
// into the past.
struct StatusLineRig {
    FakeUsageStore store;
    FakeScanLedger ledger;
    FakeFitCache cache;
    FakeProvider provider;
    FakeWorkspaces workspaces;
    FakeBudgetStore budgetStore;
    FakeClock clock;
    ProjectNames names{workspaces};
    ReportService reports{provider, store, cache, names, clock};
    ReadingService readings{store, "fake"};
    SyncService sync{provider, ledger, readings};
    BudgetService budgets{budgetStore};
    SessionService sessions{provider, {sync, readings, reports, budgets}, store, clock};
    SessionEvent event;

    explicit StatusLineRig(std::int64_t now) : clock(now) { event.session = "s1"; }

    void speaksAt(std::int64_t ts) {
        Message m;
        m.ts = ts;
        m.session = "s1";
        m.family = "any";
        store.responses.append(m);
    }
    Reading plan(std::int64_t ts, double percent, const char *source = "statusline", const char *session = "s1") const {
        Reading r;
        r.ts = ts;
        r.provider = "fake";
        r.window = "fake.week";
        r.percent = percent;
        r.resetsAt = clock.now() + (3 * Day);
        r.source = source;
        r.session = session;
        r.account = "main";
        return r;
    }
    void shows(double percent) {
        Reading r = plan(0, percent);
        r.provider.clear();
        r.account.clear();
        event.readings = {r};
        sessions.statusLine(event);
    }
};

QByteArray assistantLine(const QString &id, const QString &ts, std::int64_t out, const QString &cwd = "/work/app",
                         const QString &model = "claude-opus-5-5", bool iterations = false) {
    QJsonObject usage{{"input_tokens", iterations ? 0 : 10},
                      {"output_tokens", iterations ? 0 : static_cast<qlonglong>(out)},
                      {"cache_read_input_tokens", iterations ? 0 : 1000},
                      {"cache_creation_input_tokens", 0}};
    if (iterations)
        usage.insert("iterations",
                     QJsonArray{QJsonObject{{"input_tokens", 10},
                                            {"output_tokens", static_cast<qlonglong>(out)},
                                            {"cache_read_input_tokens", 1000},
                                            {"cache_creation", QJsonObject{{"ephemeral_5m_input_tokens", 0},
                                                                           {"ephemeral_1h_input_tokens", 200}}}}});
    const QJsonObject line{{"type", "assistant"},
                           {"timestamp", ts},
                           {"sessionId", "s1"},
                           {"cwd", cwd},
                           {"message", QJsonObject{{"id", id}, {"model", model}, {"usage", usage}}}};
    return QJsonDocument(line).toJson(QJsonDocument::Compact) + "\n";
}

const char *const StatusLineFixture = R"({"rate_limits":{
            "five_hour":{"used_percentage":42.3,"resets_at":1796000000},
            "seven_day":{"used_percentage":89.1,"resets_at":"2026-12-03T13:00:00Z"}}})";
const char *const OmarchyFixture = R"json({"limitsFetchedAt":1795815372408,"limits":[
            {"label":"Weekly (7-day)","percent":0.89,"resetsAt":"2026-12-03T13:00:00+00:00"},
            {"label":"Fable Weekly","percent":0.94,"resetsAt":"2026-12-03T13:00:00+00:00"}]})json";

// The fake provider's plan over a week: every two hours one project works
// for some blocks of usage and the plan's reading rises by the rate. The
// rises are the steps the calibration fits.
struct PlanWeek {
    FakeUsageStore store;
    FakeFitCache cache;
    FakeProvider provider;
    FakeWorkspaces workspaces;
    ProjectNames names{workspaces};
    std::int64_t start = 1'000'000'000'000;
    std::int64_t resetsAt = start + Week;
    double level = 0;

    static Message response(std::int64_t ts, const QString &project, double blocks) {
        Message m;
        m.ts = ts;
        m.project = toStd(project);
        m.session = "s1";
        m.family = "any";
        m.tokens.output = static_cast<std::int64_t>(1000 * blocks);
        return m;
    }
    void read(std::int64_t ts, double percent) {
        Reading r;
        r.ts = ts;
        r.window = "fake.week";
        r.percent = percent;
        r.resetsAt = resetsAt;
        r.source = "poll";
        r.provider = "fake";
        store.stored.append(r);
    }
    // The reading at the end of step k, after `blocks` of usage at the given rate.
    void step(int k, const QString &project, double blocks, double rate) {
        const std::int64_t t = start + (2 * Hour * k);
        store.responses.append(response(t - (Hour / 2), project, blocks));
        level += blocks * rate;
        read(t, level);
    }
};

bool saveBudgets(const Budgets &budgets, const QString &path) { return BudgetFile(path).save(budgets).ok(); }
bool loadBudgets(Budgets &budgets, const QString &path) { return BudgetFile(path).load(budgets).ok(); }

void write(const QString &path, const QByteArray &contents, bool append = false) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY(file.open(append ? QIODevice::Append : QIODevice::WriteOnly));
    file.write(contents);
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// In the same anonymous namespace as the helpers: nothing else names it.
// A fake provider's plan with two projects that used 75% and 25% of a week
// whose official reading is the test's to set, and a day window that read
// the same as the week: what the default budget and the reserve act on.
struct PlanWorld {
    FakeUsageStore store;
    FakeFitCache cache;
    FakeProvider provider;
    FakeWorkspaces workspaces;
    ProjectNames names{workspaces};
    std::int64_t now = 1'000'000'000'000;
    FakeClock clock{now};
    ReportService reports{provider, store, cache, names, clock};

    explicit PlanWorld(double percent) {
        Message a;
        a.ts = now - Hour;
        a.project = "/p/a";
        a.session = "s1";
        a.family = "any";
        a.tokens.output = 3000;
        Message b = a;
        b.project = "/p/b";
        b.tokens.output = 1000;
        store.responses = {a, b};
        setPlan(percent);
    }
    void setPlan(double percent) {
        Reading week;
        week.ts = now - Hour;
        week.window = "fake.week";
        week.percent = percent;
        week.resetsAt = now + (24 * Hour);
        week.source = "poll";
        week.provider = "fake";
        Reading day = week;
        day.window = "fake.day";
        day.resetsAt = now + (2 * Hour);
        store.stored = {week, day};
    }
};

// Restores the environment a test changed, even when it fails half way.
struct EnvGuard {
    // What each variable was before the test changed it; null when it was unset.
    QList<std::pair<QByteArray, std::optional<QByteArray>>> before;
    void set(const char *name, const QString &value) {
        before.append({name, qEnvironmentVariableIsSet(name) ? std::optional(qgetenv(name)) : std::nullopt});
        qputenv(name, value.toUtf8());
    }
    EnvGuard() = default;
    EnvGuard(const EnvGuard &) = delete;
    EnvGuard &operator=(const EnvGuard &) = delete;
    EnvGuard(EnvGuard &&) = delete;
    EnvGuard &operator=(EnvGuard &&) = delete;
    ~EnvGuard() {
        // Back to front, so a variable set twice ends as it began.
        for (auto it = before.crbegin(); it != before.crend(); ++it) {
            if (it->second)
                qputenv(it->first.constData(), *it->second);
            else
                qunsetenv(it->first.constData());
        }
    }
};

// agy's folders under a temp directory: the brain with a transcript per
// conversation, and the summaries database that says where each was started.
struct AgyWorld {
    QTemporaryDir dir;
    [[nodiscard]] QString root() const { return dir.filePath("gemini"); }
    [[nodiscard]] QString brain() const { return root() + "/antigravity-cli/brain"; }
    [[nodiscard]] QString summaries() const { return root() + "/antigravity-cli/conversation_summaries.db"; }
    [[nodiscard]] QString transcript(const QString &conversation) const {
        return brain() + "/" + conversation + "/.system_generated/logs/transcript.jsonl";
    }
    void summary(const QString &conversation, const QString &workspaceUris, const QString &parent = {}) const {
        QDir().mkpath(QFileInfo(summaries()).absolutePath());
        const QString name = "agy-fixture-" + conversation;
        {
            QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", name);
            db.setDatabaseName(summaries());
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec("CREATE TABLE IF NOT EXISTS conversation_summaries(conversation_id TEXT PRIMARY KEY, "
                           "workspace_uris TEXT, parent_conversation_id TEXT, nesting_depth INTEGER)"));
            q.prepare("INSERT OR REPLACE INTO conversation_summaries VALUES(?, ?, ?, 0)");
            q.addBindValue(conversation);
            q.addBindValue(workspaceUris);
            q.addBindValue(parent);
            QVERIFY(q.exec());
        }
        QSqlDatabase::removeDatabase(name);
    }
    // The JSON array of file:// URIs agy keeps as a conversation's workspaces.
    static QString uris(const QStringList &list) {
        return QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(list)).toJson(QJsonDocument::Compact));
    }
    // A model step, as agy's transcript writes one (made-up numbers).
    static QByteArray step(int index, const QString &model, int input, int output, int cacheRead,
                           const QString &at = "2026-12-03T01:42:34Z") {
        const QJsonObject o{{"step_index", index},        {"source", "MODEL"},
                            {"type", "PLANNER_RESPONSE"}, {"status", "DONE"},
                            {"created_at", at},           {"model", model},
                            {"input_tokens", input},      {"cache_read_tokens", cacheRead},
                            {"output_tokens", output}};
        return QJsonDocument(o).toJson(QJsonDocument::Compact) + "\n";
    }
};

// What a scan handed over, and the sink that takes it.
struct AgyHandedOver {
    std::vector<ScanBatch> batches;
    [[nodiscard]] BatchSink sink() {
        return [this](const ScanBatch &batch) {
            batches.push_back(batch);
            return static_cast<int>(batch.messages.size());
        };
    }
    [[nodiscard]] std::vector<Message> messages() const {
        std::vector<Message> all;
        for (const ScanBatch &batch : batches)
            all.insert(all.end(), batch.messages.begin(), batch.messages.end());
        return all;
    }
};

// A stand-in for `agy`: logs each call, then prints the file or fails.
struct AgyStub {
    QString path, log, json, failing;
    AgyStub(const QString &dir, const QByteArray &answer) {
        path = dir + "/agy";
        log = dir + "/agy.log";
        json = dir + "/agy.json";
        failing = dir + "/agy.failing";
        write(json, answer);
        write(path, ("#!/bin/sh\necho \"$*\" >>'" + log + "'\nif [ -f '" + failing
                     + "' ]; then echo 'Error: offline' >&2; exit 1; fi\ncat '" + json + "'\n")
                        .toUtf8());
        QFile(path).setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }
    [[nodiscard]] int calls() const {
        QFile file(log);
        return file.open(QIODevice::ReadOnly) ? static_cast<int>(file.readAll().count('\n')) : 0;
    }
    void fail(bool on) const {
        if (on)
            write(failing, "x");
        else
            QFile::remove(failing);
    }
};

// What `agy usage --json` answers (made-up numbers): Gemini 10% and 25% used with
// windows running, the third-party group never used (its weekly bucket at the
// epoch, its 5-hour one with no reset at all, as agy answers for a group that
// starts on first use). The resets are relative to now, so the fixture does not expire.
struct AgyUsage {
    QString weeklyReset = QDateTime::currentDateTimeUtc().addDays(3).toString(Qt::ISODate);
    QString fiveHourReset = QDateTime::currentDateTimeUtc().addSecs(2LL * 3600).toString(Qt::ISODate);
    [[nodiscard]] QByteArray answer() const {
        const auto bucket = [](const char *id, double remaining, const QJsonValue &reset) {
            return QJsonObject{{"id", id}, {"remaining_fraction", remaining}, {"reset_time", reset}};
        };
        const QString epoch = "1970-01-01T00:00:00Z";
        const QJsonObject gemini{{"name", "Gemini Models"},
                                 {"buckets", QJsonArray{bucket("gemini-weekly", 0.9, weeklyReset),
                                                        bucket("gemini-5h", 0.75, fiveHourReset)}}};
        const QJsonObject others{{"name", "Claude and GPT models"},
                                 {"buckets", QJsonArray{bucket("3p-weekly", 1, epoch), bucket("3p-5h", 1, QJsonValue()),
                                                        bucket("mystery-weekly", 0.5, weeklyReset)}}};
        const QJsonObject root{
            {"status", "SUCCESS"},
            {"command", QJsonObject{{"name", "usage"}, {"data", QJsonObject{{"groups", QJsonArray{gemini, others}}}}}}};
        return QJsonDocument(root).toJson(QJsonDocument::Compact);
    }
    [[nodiscard]] std::int64_t weeklyResetMs() const {
        return QDateTime::fromString(weeklyReset, Qt::ISODate).toMSecsSinceEpoch();
    }
};

// Makes a cache due again, as if its last fetch were long ago.
void ageAgyCache(const QString &path) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QJsonObject state = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    state.insert("fetchedAt", 1);
    state.insert("nextAttemptAt", 0);
    write(path, QJsonDocument(state).toJson(QJsonDocument::Compact));
}

// A made-up certificate and its key, NAME.crt and NAME.key in `dir`: signed
// by the authority `by` (NAME's own when empty), with the subject alternative
// names `san` (in openssl's form) when given.
bool makeCertificate(const QTemporaryDir &dir, const QString &name, const QString &by = {}, const QString &san = {}) {
    QStringList args{"req",
                     "-x509",
                     "-newkey",
                     "ec",
                     "-pkeyopt",
                     "ec_paramgen_curve:P-256",
                     "-nodes",
                     "-days",
                     "2",
                     "-subj",
                     "/CN=" + name,
                     "-keyout",
                     dir.filePath(name + ".key"),
                     "-out",
                     dir.filePath(name + ".crt")};
    if (!by.isEmpty())
        args << "-CA" << dir.filePath(by + ".crt") << "-CAkey" << dir.filePath(by + ".key") << "-addext"
             << "basicConstraints=critical,CA:FALSE";
    if (!san.isEmpty())
        args << "-addext" << "subjectAltName=" + san;
    QProcess openssl;
    openssl.start("openssl", args);
    return openssl.waitForFinished(30000) && openssl.exitStatus() == QProcess::NormalExit && openssl.exitCode() == 0;
}

// Copies NAME.EXT in `dir` over `live`, as a renewal writes a file in place.
bool installFile(const QTemporaryDir &dir, const QString &name, const QString &live) {
    const QString path = dir.filePath(live);
    return (!QFile::exists(path) || QFile::remove(path)) && QFile::copy(dir.filePath(name), path);
}

// The status line the answer to `request` starts with, on a socket that is
// connecting; empty when the connection ends first.
QByteArray statusLineOf(QAbstractSocket &socket, const QByteArray &request) {
    socket.write(request);
    QByteArray answer;
    static_cast<void>(QTest::qWaitFor(
        [&socket, &answer] {
            answer += socket.readAll();
            return answer.contains("\r\n") || socket.state() == QAbstractSocket::UnconnectedState;
        },
        QDeadlineTimer(10000)));
    return answer.contains("\r\n") ? answer.left(answer.indexOf("\r\n")) : QByteArray();
}

// A GET of `path` from a hub's plain HTTP listener on this machine.
QByteArray plainGet(quint16 port, const QByteArray &path) {
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, port);
    return statusLineOf(socket, "GET " + path + " HTTP/1.1\r\nHost: localhost\r\n\r\n");
}

// Lets nobody in: for what a hub answers without asking who calls.
struct Nobody : HubAuthorizer {
    [[nodiscard]] HubCaller access(const QHttpServerRequest & /*request*/,
                                   const std::vector<HubAction> & /*actions*/) const override {
        return {};
    }
    [[nodiscard]] QString needed() const override { return {}; }
};

// A hub's service and reports over fakes.
struct FakeHub {
    FakeHubStore store;
    FakeClock clock{1'000};
    HubService service{store, clock};
    FakeUsageStore usage;
    FakeFitCache cache;
    FakeBudgetStore budgets;
    FakeWorkspaces workspaces;
    ProjectNames names{workspaces};
    FleetReports reports{{}, {store, usage, cache, budgets}, names, clock};
};

// The status line and JSON body of a request (a GET, or a POST of `body`)
// of `path` to a hub's plain HTTP listener on this machine.
std::pair<QByteArray, QJsonObject> hubRequest(quint16 port, const QByteArray &path, const QByteArray *body) {
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, port);
    if (body)
        socket.write("POST " + path
                     + " HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/json\r\n"
                       "Content-Length: "
                     + QByteArray::number(body->size()) + "\r\n\r\n" + *body);
    else
        socket.write("GET " + path + " HTTP/1.1\r\nHost: localhost\r\n\r\n");
    QByteArray answer;
    const auto complete = [&answer] {
        const qsizetype end = answer.indexOf("\r\n\r\n");
        if (end < 0)
            return false;
        static const QRegularExpression length("content-length: *([0-9]+)", QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch match = length.match(QString::fromLatin1(answer.left(end)));
        return match.hasMatch() && answer.size() - end - 4 >= match.captured(1).toLongLong();
    };
    static_cast<void>(QTest::qWaitFor(
        [&socket, &answer, &complete] {
            answer += socket.readAll();
            return complete() || socket.state() == QAbstractSocket::UnconnectedState;
        },
        QDeadlineTimer(10000)));
    const qsizetype end = answer.indexOf("\r\n\r\n");
    return {answer.left(answer.indexOf("\r\n")), QJsonDocument::fromJson(answer.mid(end + 4)).object()};
}

std::pair<QByteArray, QJsonObject> hubGet(quint16 port, const QByteArray &path) {
    return hubRequest(port, path, nullptr);
}

std::pair<QByteArray, QJsonObject> hubPost(quint16 port, const QByteArray &path, const QByteArray &body) {
    return hubRequest(port, path, &body);
}

// Lets everybody do everything: for what a hub answers a caller it lets in.
struct Anyone : HubAuthorizer {
    [[nodiscard]] HubCaller access(const QHttpServerRequest & /*request*/,
                                   const std::vector<HubAction> & /*actions*/) const override {
        return {HubCaller::Verdict::Allowed, "anyone", {}, {}, {}};
    }
    [[nodiscard]] QString needed() const override { return {}; }
};

// A request to a hub's plain HTTP listener on this machine, with an
// Authorization header when `authorization` isn't empty: its status line and
// its body as it came.
// The whole answer: its head and body as they came.
QByteArray hubAnswer(quint16 port, const QByteArray &method, const QByteArray &path, const QByteArray &authorization,
                     const QByteArray &body = {}) {
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, port);
    QByteArray request = method + " " + path + " HTTP/1.1\r\nHost: localhost\r\n";
    if (!authorization.isEmpty())
        request += "Authorization: " + authorization + "\r\n";
    if (method == "POST")
        request += "Content-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n";
    socket.write(request + "\r\n" + body);
    QByteArray answer;
    const auto complete = [&answer] {
        const qsizetype end = answer.indexOf("\r\n\r\n");
        if (end < 0)
            return false;
        static const QRegularExpression length("content-length: *([0-9]+)", QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch match = length.match(QString::fromLatin1(answer.left(end)));
        return match.hasMatch() && answer.size() - end - 4 >= match.captured(1).toLongLong();
    };
    static_cast<void>(QTest::qWaitFor(
        [&socket, &answer, &complete] {
            answer += socket.readAll();
            return complete() || socket.state() == QAbstractSocket::UnconnectedState;
        },
        QDeadlineTimer(10000)));
    return answer;
}

std::pair<QByteArray, QByteArray> hubCall(quint16 port, const QByteArray &method, const QByteArray &path,
                                          const QByteArray &authorization, const QByteArray &body = {}) {
    const QByteArray answer = hubAnswer(port, method, path, authorization, body);
    return {answer.left(answer.indexOf("\r\n")), answer.mid(answer.indexOf("\r\n\r\n") + 4)};
}

QByteArray base64url(const QByteArray &bytes) {
    return bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

using Bytes = std::vector<unsigned char>;

QByteArray bytesToQt(const Bytes &bytes) {
    QByteArray out;
    out.reserve(static_cast<qsizetype>(bytes.size()));
    for (const unsigned char byte : bytes)
        out.append(static_cast<char>(byte));
    return out;
}

// A number of a key's, big-endian, padded to `pad` bytes when given.
QByteArray bignumBytes(const EVP_PKEY *key, const char *name, int pad = 0) {
    BIGNUM *bn = nullptr;
    if (EVP_PKEY_get_bn_param(key, name, &bn) != 1)
        return {};
    Bytes bytes(static_cast<std::size_t>(pad > 0 ? pad : BN_num_bytes(bn)));
    BN_bn2binpad(bn, bytes.data(), static_cast<int>(bytes.size()));
    BN_free(bn);
    return bytesToQt(bytes);
}

using TestKey = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;

TestKey generateKey(bool rsa) {
    const std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> context(
        EVP_PKEY_CTX_new_from_name(nullptr, rsa ? "RSA" : "EC", nullptr), &EVP_PKEY_CTX_free);
    EVP_PKEY *key = nullptr;
    if (!context || EVP_PKEY_keygen_init(context.get()) != 1
        || (rsa ? EVP_PKEY_CTX_set_rsa_keygen_bits(context.get(), 2048)
                : EVP_PKEY_CTX_set_group_name(context.get(), "P-256"))
               != 1
        || EVP_PKEY_generate(context.get(), &key) != 1)
        return {nullptr, &EVP_PKEY_free};
    return {key, &EVP_PKEY_free};
}

// An issuer's signing key, for tokens signed as an OIDC provider would.
struct TestSigner {
    TestKey key;
    QString kid;
    QString alg;  // "RS256" or "ES256"

    // The key is made first, from the algorithm before it is moved.
    TestSigner(QString id, QString algorithm)
        : key(generateKey(algorithm == "RS256")), kid(std::move(id)), alg(std::move(algorithm)) {}

    // Its public half, as a JWKS lists it.
    [[nodiscard]] QJsonObject jwk() const {
        if (alg == "RS256")
            return {{"kty", "RSA"},
                    {"kid", kid},
                    {"use", "sig"},
                    {"alg", alg},
                    {"n", QString::fromLatin1(base64url(bignumBytes(key.get(), OSSL_PKEY_PARAM_RSA_N)))},
                    {"e", QString::fromLatin1(base64url(bignumBytes(key.get(), OSSL_PKEY_PARAM_RSA_E)))}};
        return {{"kty", "EC"},
                {"kid", kid},
                {"crv", "P-256"},
                {"x", QString::fromLatin1(base64url(bignumBytes(key.get(), OSSL_PKEY_PARAM_EC_PUB_X, 32)))},
                {"y", QString::fromLatin1(base64url(bignumBytes(key.get(), OSSL_PKEY_PARAM_EC_PUB_Y, 32)))}};
    }

    [[nodiscard]] QByteArray signature(const QByteArray &input) const {
        const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
        const Bytes data(input.cbegin(), input.cend());
        size_t size = 0;
        if (EVP_DigestSignInit(context.get(), nullptr, EVP_sha256(), nullptr, key.get()) != 1
            || EVP_DigestSign(context.get(), nullptr, &size, data.data(), data.size()) != 1)
            return {};
        Bytes sig(size);
        if (EVP_DigestSign(context.get(), sig.data(), &size, data.data(), data.size()) != 1)
            return {};
        sig.resize(size);
        if (alg == "RS256")
            return bytesToQt(sig);
        // JOSE's r || s, from OpenSSL's DER.
        const unsigned char *der = sig.data();
        const std::unique_ptr<ECDSA_SIG, decltype(&ECDSA_SIG_free)> parsed(
            d2i_ECDSA_SIG(nullptr, &der, static_cast<long>(sig.size())), &ECDSA_SIG_free);
        Bytes r(32);
        Bytes s(32);
        BN_bn2binpad(ECDSA_SIG_get0_r(parsed.get()), r.data(), 32);
        BN_bn2binpad(ECDSA_SIG_get0_s(parsed.get()), s.data(), 32);
        return bytesToQt(r) + bytesToQt(s);
    }

    // A token of `claims`, signed, with `header` over the usual one.
    [[nodiscard]] QByteArray token(const QJsonObject &claims, const QJsonObject &header = {}) const {
        QJsonObject h{{"alg", alg}, {"typ", "JWT"}, {"kid", kid}};
        for (auto it = header.begin(); it != header.end(); ++it) {
            if (it.value().isNull())
                h.remove(it.key());
            else
                h.insert(it.key(), it.value());
        }
        const QByteArray input = base64url(QJsonDocument(h).toJson(QJsonDocument::Compact)) + '.'
                                 + base64url(QJsonDocument(claims).toJson(QJsonDocument::Compact));
        return input + '.' + base64url(signature(input));
    }
};

QByteArray jwksOf(const std::vector<const TestSigner *> &signers) {
    QJsonArray keys;
    for (const TestSigner *signer : signers)
        keys.append(signer->jwk());
    return QJsonDocument(QJsonObject{{"keys", keys}}).toJson(QJsonDocument::Compact);
}

// Answers what `bodies` has for a URL, and counts what it is asked.
struct FakeFetcher : OidcFetcher {
    std::map<QString, QByteArray> bodies;
    std::map<QString, int> asked;
    std::function<void()> during;  // run inside each fetch
    [[nodiscard]] std::optional<QByteArray> get(const QUrl &url, QString *error) override {
        ++asked[url.toString()];
        if (during)
            during();
        const auto found = bodies.find(url.toString());
        if (found == bodies.end()) {
            *error = "no answer from " + url.toString();
            return std::nullopt;
        }
        return found->second;
    }
};

// An OIDC issuer that a test's verifier fetches its keys from: an RSA and an
// EC key, at https://issuer.example/jwks by discovery.
struct TestIssuer {
    static constexpr std::int64_t Now = 1'800'000'000'000;
    static constexpr qint64 NowSeconds = Now / 1000;
    TestSigner rsa{"rsa-1", "RS256"};
    TestSigner ec{"ec-1", "ES256"};
    FakeFetcher fetcher;
    FakeClock clock{Now};

    TestIssuer() {
        fetcher.bodies["https://issuer.example/.well-known/openid-configuration"] =
            R"({"issuer": "https://issuer.example/", "jwks_uri": "https://issuer.example/jwks"})";
        fetcher.bodies["https://issuer.example/jwks"] = jwksOf({&rsa, &ec});
    }

    [[nodiscard]] static OidcConfig config() {
        OidcConfig config;
        config.issuer = "https://issuer.example/";
        config.audiences = {"allot-hub", "scope"};
        return config;
    }

    // Claims a hub takes, with `changes` over them (a null value removes one).
    [[nodiscard]] static QJsonObject claims(const QJsonObject &changes = {}) {
        QJsonObject claims{{"iss", "https://issuer.example/"},
                           {"aud", "allot-hub"},
                           {"sub", "kaz"},
                           {"exp", static_cast<qint64>(NowSeconds + 300)},
                           {"iat", static_cast<qint64>(NowSeconds)}};
        for (auto it = changes.begin(); it != changes.end(); ++it) {
            if (it.value().isNull())
                claims.remove(it.key());
            else
                claims.insert(it.key(), it.value());
        }
        return claims;
    }
};

// A hub with one account's usage over two machines, for its dispatch check:
// "personal" read 60% of fake.week a minute ago, shop and blog each used half.
struct DispatchFleet {
    static constexpr std::int64_t Now = 1'800'000'000'000;
    const FakeProvider declared;
    FakeUsageStore usage;
    FakeHubStore hub;
    FakeFitCache cache;
    FakeBudgetStore budgets;
    const FakeWorkspaces workspaces;
    const ProjectNames names{workspaces};
    const FakeClock clock{Now};
    const FleetReports fleet{{declared.info()}, {hub, usage, cache, budgets}, names, clock};
    Reading level;

    DispatchFleet() {
        const auto used = [this](const char *project, const char *session) {
            Message m;
            m.ts = Now - Hour;
            m.project = project;
            m.session = session;
            m.tokens.output = 300;
            usage.responses.append(m);
        };
        used("shop", "vm-1");
        used("blog", "vm-2");
        level.provider = "fake";
        level.account = "personal";
        level.window = "fake.week";
        level.percent = 60;
        level.ts = Now - Minute;
        level.resetsAt = Now + Day;
        level.source = "test";
        usage.stored = {level};
        hub.latest = {level};
        hub.sessions = {{"vm-1", "personal", Now - Hour, "fake"}, {"vm-2", "personal", Now - Hour, "fake"}};
        // shop is near its budget (30% of 35), blog over its own (30% of 25).
        budgets.stored.set("shop", Budget::of({{"fake.week", 35}}));
        budgets.stored.set("blog", Budget::of({{"fake.week", 25}}));
        budgets.stored.setDefaultBudget(Budget::of({{"fake.week", 50}}));
    }
    [[nodiscard]] FleetReports::BudgetAnswer ask(const std::string &project, Priority priority = Priority::Normal,
                                                 const std::string &account = "personal") const {
        return fleet.budget({"fake", account, project, priority, ""});
    }
};

// A hub's database as a busy fleet leaves it: 60 days of responses of four
// accounts over three machines, in sessions of 50 of which every tenth
// changes account half way, their readings, and a token account's usage.
// Written with SQL, as pushing this much would take most of a test's time.
struct BusyFleet {
    static constexpr std::int64_t Now = 1'800'000'000'000;

    [[nodiscard]] static bool fill(const QString &path, int responses, int readingsEach) {
        SqliteStore store(path);
        SqliteHub hub(store);
        QSqlQuery q(store.db());
        // proj-0 to proj-11 are used throughout. The first ten days also have projects that never ran again.
        const QString messages = QStringLiteral(
            "WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i + 1 FROM n WHERE i + 1 < %1)"
            " INSERT INTO messages(provider, id, ts, project, session, model, family, input, output, cw5m, cw1h, cr,"
            " account, machine) SELECT 'fake', 'm' || i, %2 - 5184000000 + i * (5184000000 / %1),"
            " CASE WHEN i < %1 / 6 AND i / 50 % 5 = 0 THEN 'archive' WHEN i < %1 / 6 AND i / 50 % 5 = 1 THEN 'mono'"
            " WHEN i < %1 / 6 AND i / 50 % 5 = 2 THEN '/home/me/keyed' WHEN i / 50 % 12 = 11 THEN 'old-name'"
            " ELSE 'proj-' || (i / 50 % 12) END,"
            " 's' || (i / 50), 'big-1', CASE WHEN i % 3 = 0 THEN 'big' ELSE 'small' END, 5 + i % 40, 100 + i % 700, 0, 0,"
            " i % 9000, CASE WHEN i % 97 = 5 THEN NULL ELSE trim(substr('main    personalwork    spare   ',"
            " 1 + 8 * ((i / 50 + (i / 50 % 10 = 0 AND i % 50 >= 25)) % 4), 8)) END,"
            " 'vm-' || (i / 50 % 3) FROM n");
        const QString readings = QStringLiteral(
            "WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i + 1 FROM n WHERE i + 1 < %2),"
            " a(account, k) AS (VALUES('main', 0), ('personal', 0), ('work', 1), ('spare', 2)),"
            " w(window, length) AS (VALUES('fake.week', 604800000), ('fake.day', 86400000)),"
            " r(account, k, window, length, ts) AS (SELECT account, k, window, length, %1 - 60000 - i * (5184000000 / %2) FROM n, a, w)"
            " INSERT INTO readings(provider, machine, ts, source, window, percent, resets_at, account)"
            " SELECT 'fake', 'vm-' || k, ts - (account = 'main'), 'test', window,"
            " round((30 + 20 * k) * ((ts - %1 + (k + 1) * 150000000 + 70 * length) % length) / length, 1),"
            " ts + length - ((ts - %1 + (k + 1) * 150000000 + 70 * length) % length), account FROM r");
        // An account whose week ended three days ago and hasn't been used since.
        const QString idle = QStringLiteral(
            "INSERT INTO readings(provider, machine, ts, source, window, percent, resets_at, account) VALUES"
            " ('fake', 'vm-0', %1 - 60000, 'test', 'fake.week', 80, %1 - 259200000, 'idle')");
        const QString token = QStringLiteral("INSERT INTO messages(provider, id, ts, project, output, account, machine)"
                                             " VALUES('openai-chatgpt', 't1', %1, 'proj-1', 10, 'demo', 'vm-0'),"
                                             " ('openai-chatgpt', 't2', %1, 'proj-1', 10, 'capped', 'vm-0')");
        return store.ok() && q.exec(messages.arg(responses).arg(Now)) && q.exec(readings.arg(Now).arg(readingsEach))
               && q.exec(idle.arg(Now)) && q.exec(token.arg(Now - Hour))
               && q.exec("INSERT INTO project_keys(path, key) VALUES('/home/me/keyed', 'forge/me/keyed')")
               && q.exec("INSERT INTO machines(machine, last_push) VALUES('vm-0', 1), ('vm-1', 2), ('vm-2', 3)")
               && q.exec(
                   QStringLiteral("INSERT INTO limits(provider, machine, account, ts, session, model, code, retry_at)"
                                  " VALUES('openai-chatgpt', 'vm-0', 'capped', %1, 's', 'm', 'c', 0)")
                       .arg(Now - Minute))
               && hub.setAccountAlias("main", "personal");
    }

    // Its metered accounts, one the hub never heard of, and the token ones.
    [[nodiscard]] static std::vector<SelectCandidate> candidates() {
        return {{"idle", "fake", "idle", "big", CandidateTier::Subscription},
                {"personal", "fake", "personal", "", CandidateTier::Subscription},
                {"work", "fake", "work", "big", CandidateTier::Subscription},
                {"spare", "fake", "spare", "", CandidateTier::Subscription},
                {"unseen", "fake", "unseen", "", CandidateTier::Subscription},
                {"capped", "openai-chatgpt", "capped", "", CandidateTier::Subscription},
                {"demo", "openai-chatgpt", "demo", "", CandidateTier::Subscription},
                {"api", "metered", "default", "", CandidateTier::Overflow}};
    }
};

// The fleet's reports over such a database, and what its dispatch answers
// have to be, worked out from the status reports: those have every project.
struct BusyReports {
    SqliteStore store;
    SqliteHub hub{store};
    FakeBudgetStore budgets;
    const FakeWorkspaces workspaces;
    const ProjectNames names{workspaces};
    const FakeClock clock{BusyFleet::Now};
    const FleetReports fleet;
    const HubService service;
    // What report() and pool() read, once: nothing changes between two answers.
    mutable std::map<std::string, std::optional<Report>> reports;
    mutable std::vector<Pool> pools;

    explicit BusyReports(const QString &path, bool onUse = false)
        : store(path), fleet({weeksThatStart(onUse)}, {hub, hub, store, budgets}, names, clock, "openai-chatgpt"),
          service(hub, clock, {weeksThatStart(onUse)}, "openai-chatgpt") {
        budgets.stored.set("proj-1", Budget::of({{"fake.week", 3}}));
        budgets.stored.set("proj-2", Budget::of({{"fake.week", 1}, {"fake.day", 60}}));
        budgets.stored.setDefaultBudget(Budget::of({{"fake.week", 5}}));
        budgets.stored.setReserve(Budget::of({{"fake.week", 50}}));
        budgets.stored.setReserveUser("mono", true);
        static_cast<void>(budgets.stored.merge("old-name", "proj-1"));
    }

    [[nodiscard]] static ProviderInfo weeksThatStart(bool onUse) {
        ProviderInfo info = FakeProvider().declared;
        if (onUse)
            info.windows.front().reset = WindowSpec::Reset::OnUse;
        return info;
    }

    // A project with no usage at all, held to the default budget.
    [[nodiscard]] ProjectUsage unused(const Report &report, const std::string &project) const {
        ProjectUsage usage;
        usage.path = project;
        usage.reserveUser = budgets.stored.isReserveUser(project);
        const Budget budget = budgets.stored.applied(project).budget;
        const std::string primary = report.primary().spec.id;
        for (const WindowState &w : report.windows) {
            WindowUsage &u = usage.windows[w.spec.id];
            u.percent = w.known || w.fit.calibrated ? 0 : -1;
            u.budget = budget.follows(w.spec.id, primary) && !w.available() ? -1 : budget.effective(w.spec.id, primary);
            if (!usage.reserveUser && (w.reserveState() == "near" || w.reserveState() == "reached"))
                u.reserve = std::string(w.reserveState());
        }
        return usage;
    }

    const std::optional<Report> &report(const std::string &account) const {
        const auto known = reports.find(account);
        return known != reports.end() ? known->second
                                      : reports.emplace(account, fleet.status("fake", account).report).first->second;
    }

    [[nodiscard]] std::optional<Pool> pool(const std::string &provider, const std::string &account) const {
        if (pools.empty())
            pools = service.pools().pools;
        for (const Pool &each : pools)
            if (each.provider == provider && each.account == account)
                return each;
        return std::nullopt;
    }

    [[nodiscard]] DispatchDecision decide(const FleetReports::BudgetQuestion &question) const {
        const Report report = this->report(question.account).value_or(Report());
        const std::optional<Pool> read = pool(question.provider, question.account);
        const DispatchQuery query{question.priority, question.group, read && read->fresh};
        if (question.project.empty())
            return decideDispatch(report, nullptr, query);
        const std::string project = budgets.stored.resolve(question.project);
        const auto exact = std::find_if(report.projects.cbegin(), report.projects.cend(),
                                        [&project](const ProjectUsage &each) { return each.path == project; });
        const ProjectUsage *usage = exact != report.projects.cend() ? &*exact : report.find(project);
        const ProjectUsage none = unused(report, project);
        return decideDispatch(report, usage != nullptr ? usage : &none, query);
    }

    [[nodiscard]] CandidateState assess(const FleetReports::SelectQuestion &question, std::size_t order) const {
        const SelectCandidate &candidate = question.candidates[order];
        if (candidate.tier == CandidateTier::Overflow)
            return overflowCandidate(candidate, order, question.priority);
        const std::optional<Pool> read = pool(candidate.provider, candidate.account);
        if (candidate.provider == "openai-chatgpt")
            return knownCandidate(candidate, order,
                                  decideByLimit(read && read->limited, read ? read->retryAt : 0, question.priority),
                                  {});
        const std::optional<Report> &found = report(candidate.account);
        if (!found)
            return unknownCandidate(candidate, order, question.priority);
        const DispatchDecision decision =
            decide({candidate.provider, candidate.account, question.project, question.priority, candidate.group});
        return knownCandidate(candidate, order, decision,
                              candidateWindows(*found, candidate.group, read ? &*read : nullptr));
    }

    [[nodiscard]] FleetReports::SelectAnswer select(const FleetReports::SelectQuestion &question) const {
        std::vector<CandidateState> states;
        states.reserve(question.candidates.size());
        for (std::size_t i = 0; i < question.candidates.size(); ++i)
            states.push_back(assess(question, i));
        FleetReports::SelectAnswer answer;
        answer.ranked = rankCandidates(std::move(states), question.options);
        answer.selection = summarizeSelection(answer.ranked);
        return answer;
    }
};

// A report of the fake provider's two windows, half used, that reset at
// their ends; fake.day only counts the "big" models.
Report dispatchReport(std::int64_t now) {
    const FakeProvider provider;
    Report report;
    report.now = now;
    report.provider = provider.info().id;
    for (const WindowSpec &spec : provider.info().windows) {
        WindowState w;
        w.spec = spec;
        w.known = true;
        w.current = 50;
        w.resetsAt = now + spec.length;
        report.windows.push_back(w);
    }
    report.windows[1].spec.modelFilter = "big";
    return report;
}

// A window of a candidate, as read: running unless it starts on use and nothing was sent.
SelectWindow selectWindow(const char *id, double percent, std::int64_t resetsAt, std::int64_t length,
                          bool onUse = false) {
    SelectWindow w;
    w.window = id;
    w.percent = percent;
    w.resetsAt = resetsAt;
    w.length = length;
    w.onUse = onUse;
    w.read = percent > 0 || resetsAt > 0;
    w.active = !onUse || resetsAt > 0 || percent > 0;
    return w;
}

// Within budget, on fresh readings.
DispatchDecision freshOk() {
    DispatchDecision d;
    d.fresh = true;
    return d;
}

// A subscription the hub has a report of, within its budgets on fresh readings unless decided otherwise.
CandidateState selectKnown(const char *id, std::size_t order, std::vector<SelectWindow> windows,
                           const DispatchDecision &decision = freshOk()) {
    return knownCandidate({id, "fake", id, "", CandidateTier::Subscription}, order, decision, std::move(windows));
}

// The ids of ranked candidates, in order.
std::vector<std::string> rankedIds(const std::vector<CandidateState> &ranked) {
    std::vector<std::string> ids;
    ids.reserve(ranked.size());
    for (const CandidateState &s : ranked)
        ids.push_back(s.candidate.id);
    return ids;
}

class AllotTests : public QObject {
    Q_OBJECT

  public:
    explicit AllotTests(QObject *parent = nullptr) : QObject(parent) {}

  private Q_SLOTS:
    void parsesAssistantResponses() {
        Message m;
        std::string cwd;
        QVERIFY(Scanner::parseLine(assistantLine("msg_1", "2026-11-27T10:00:00.000Z", 500).toStdString(), m, &cwd));
        QCOMPARE(m.id, QString("msg_1"));
        QCOMPARE(m.tokens.output, 500);
        QCOMPARE(m.tokens.cacheRead, 1000);
        QCOMPARE(toQt(m.family), QString("opus"));
        QCOMPARE(cwd, QString("/work/app"));
    }

    // The transcript readers have no Qt, so that they run where it isn't
    // installed; what replaced Qt's parts has to answer as Qt's did.
    void plainJsonReadsWhatQtReads() {
        const QByteArrayList accepted{
            R"({"v":"plain"})",
            "\n{\"v\":\"a\\\"b\\\\c\\/d\\b\\f\\n\\r\\t\"}",
            R"({"v":"\u00e9\ud83d\ude00 é😀"})",
            R"({"v":12})",
            R"({"v":-0.5e+3})",
            R"({"v":0})",
            R"({"v":null})",
            R"({"v":true})",
            R"({"v":1,"v":2})",
            R"({"\u0076":"escaped name"})",
            R"( { "a" : [ ] , "b" : { } , "v" : "spaced" } )",
            R"({"a":[[1,[2,{"v":3}]],{"v":4}],"v":5})",
            R"({})",
            R"({"v":[1,2]})",
        };
        for (const QByteArray &text : accepted) {
            QJsonParseError error{};
            const QJsonValue expected = QJsonDocument::fromJson(text, &error).object().value("v");
            QVERIFY2(error.error == QJsonParseError::NoError, text.constData());
            const Plain::Json json(text.toStdString());
            QVERIFY2(json.root().exists(), text.constData());
            const Plain::JsonValue found = json.root()["v"];
            QCOMPARE(found.exists(), !expected.isUndefined());
            QCOMPARE(found.text(), toStd(expected.toString()));
            QCOMPARE(found.number(), expected.toDouble());
            QCOMPARE(found.isString(), expected.isString());
            QCOMPARE(found.isNumber(), expected.isDouble());
        }
        const QByteArrayList refused{"",
                                     "{",
                                     "}",
                                     "{]",
                                     "[1,]",
                                     "{\"v\":}",
                                     "{\"v\" 1}",
                                     "{\"v\":1,}",
                                     "{v:1}",
                                     "[1 2]",
                                     "{} {}",
                                     "[01]",
                                     "[1e]",
                                     "[-]",
                                     "[nul]",
                                     "[\"open]",
                                     R"(["\u12g4"])",
                                     "[\"\\u12",
                                     "[\"\xff\"]",
                                     "[\"\xed\xa0\x80\"]"};
        for (const QByteArray &text : refused) {
            QJsonParseError error{};
            static_cast<void>(QJsonDocument::fromJson(text, &error));
            QVERIFY2(error.error != QJsonParseError::NoError, text.constData());
            QVERIFY2(!Plain::Json(text.toStdString()).root().exists(), text.constData());
        }
        // Qt lets this one through, though it isn't JSON.
        QVERIFY(!Plain::Json("[1.]").root().exists());
    }

    void plainJsonKeepsWholeNumbersExact() {
        const Plain::Json json(R"([9223372036854775807,9223372036854775808,1.75,2e3])");
        const auto first = json.root().first();
        QCOMPARE(first.integer(), std::numeric_limits<std::int64_t>::max());
        QCOMPARE(first.next().integer(), std::int64_t(0));
        QCOMPARE(first.next().next().integer(), std::int64_t(1));
        QCOMPARE(first.next().next().next().integer(), std::int64_t(2000));
    }

    void plainJsonWalksListsAndBoundsWhatItReads() {
        const Plain::Json json(R"({"list":[1,"two",{"n":3}],"huge":1e300,"tiny":1e-999})");
        std::vector<std::string> seen;
        for (Plain::JsonValue v = json.root()["list"].first(); v.exists(); v = v.next())
            seen.push_back(v.isNumber() ? std::to_string(v.integer()) : v.isString() ? v.text() : "object");
        QCOMPARE(seen, (std::vector<std::string>{"1", "two", "object"}));
        QCOMPARE(json.root()["huge"].integer(), std::int64_t(0));
        QCOMPARE(json.root()["tiny"].integer(), std::int64_t(0));
        // Asking something of a value that isn't there is harmless.
        QVERIFY(!json.root()["none"]["deeper"].first().next().exists());
        QCOMPARE(json.root()["none"].text(), std::string());
        // Half of a surrogate pair is no character.
        QCOMPARE(Plain::Json(R"(["\ud83d!"])").root().first().text(), std::string("\xEF\xBF\xBD!"));
        // A control character in a string must be escaped.
        for (const std::string &literal :
             {std::string("[\"a\nb\"]"), std::string("[\"\t\"]"), std::string("[\"\x01\"]"), std::string("[\"\x1f\"]"),
              std::string("{\"a\nb\":1}"), std::string("[\"\\\n\"]"), std::string("[\"", 2) + '\0' + "\"]"})
            QVERIFY2(!Plain::Json(literal).root().exists(), literal.c_str());
        QCOMPARE(Plain::Json(R"(["a\nb\t\u0000\u001f"])").root().first().text(), std::string("a\nb\t\0\x1f", 6));
        // What is written is always valid JSON and UTF-8.
        QCOMPARE(Plain::jsonString("é😀 \"\\\n\x01"), std::string("\"é😀 \\\"\\\\\\u000a\\u0001\""));
        QCOMPARE(Plain::jsonString(std::string("a\xff") + "b"), std::string("\"a\xEF\xBF\xBD"
                                                                            "b\""));
        QCOMPARE(Plain::jsonString("\xc3"), std::string("\"\xEF\xBF\xBD\""));
        QCOMPARE(Plain::jsonString("\xed\xa0\x80"), std::string("\"\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\""));
        const std::string written = "[" + Plain::jsonString("x\xff\xe2\x82y\n") + "]";
        QCOMPARE(Plain::Json(written).root().first().text(), std::string("x\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBDy\n"));
        QVERIFY(Plain::Json(std::string(1024, '[') + std::string(1024, ']')).root().exists());
        QVERIFY(!Plain::Json(std::string(1025, '[') + std::string(1025, ']')).root().exists());
        QVERIFY(!Plain::Json(std::string(1000000, '[')).root().exists());
    }

    void plainTimesMatchQt() {
        const QStringList texts{"2026-12-03T01:42:34Z",
                                "2026-12-03T01:42:34.125Z",
                                "2026-12-03T01:42:34.1Z",
                                "2026-12-03T01:42:34.123456789Z",
                                "2026-12-03T01:42:34.9999Z",
                                "2026-12-03T01:42:34+01:00",
                                "2026-12-03T01:42:34-0730",
                                "2026-12-03T01:42Z",
                                "2024-02-29T23:59:59Z",
                                "2000-02-29T00:00:00Z",
                                "1999-12-31T23:59:59.999Z",
                                "2026-07-03T01:42:34",
                                "2026-12-03T01:42:34",
                                "2026-02-29T00:00:00Z",
                                "2100-02-29T00:00:00Z",
                                "2026-13-01T00:00:00Z",
                                "2026-12-00T00:00:00Z",
                                "2026-12-03T25:00:00Z",
                                "2026-12-03T01:60:00Z",
                                "2026-12-03T01:42:34.Z",
                                "2026-12-03T24:00:00Z",
                                "2026-12-31T24:00:00",
                                "2026-12-03T24:00Z",
                                "2026-12-03T24:00:01Z",
                                "2026-12-03T24:00:00.5Z",
                                "2026-12-03T01:42:34,125Z",
                                "2026-12-03T01:42.5Z",
                                "2026-12-03T01:42,25Z",
                                "2026-12-03T01:42:34+14:00",
                                "2026-12-03T01:42:34-16:00",
                                "2026-12-03T01:42:34+16:01",
                                "2026-12-03T01:42:34+99:00",
                                "2026-12-03T01:42:34Zjunk",
                                "2026-12-03T01:42:34+",
                                "2026-12-03T",
                                "not a time",
                                ""};
        for (const QString &text : texts) {
            const QDateTime expected = QDateTime::fromString(text, Qt::ISODateWithMs);
            const std::int64_t ms = expected.isValid() ? expected.toMSecsSinceEpoch() : 0;
            QVERIFY2(Plain::parseIsoTime(toStd(text)) == ms,
                     qPrintable(QString("%1: %2, Qt %3").arg(text).arg(Plain::parseIsoTime(toStd(text))).arg(ms)));
        }
    }

    void plainPathsMatchQt() {
        const QStringList paths{"/work/app",    "/work/app/",     "/work//app", "//work/app",
                                "/work/./app",  "/work/x/../app", "/",          "/work/..",
                                "/work/app/..", "app/src/",       "./app",      ""};
        for (const QString &path : paths)
            QCOMPARE(toQt(Plain::cleanPath(toStd(path))), QDir::cleanPath(path));
        QCOMPARE(Plain::firstFolder("/root", "/root/a/b.jsonl"), std::string("a"));
        QCOMPARE(Plain::firstFolder("/root", "/rooted/a"), std::string());
    }

    void listsADirectoryWithoutHiddenOrLinkedFolders() {
        const QTemporaryDir dir;
        write(dir.filePath("seen.jsonl"), "x");
        write(dir.filePath(".hidden.jsonl"), "x");
        write(dir.filePath("folder/inner.jsonl"), "x");
        write(dir.filePath(".git/inner.jsonl"), "x");
        QVERIFY(QFile::link(dir.filePath("folder"), dir.filePath("link")));
        const Plain::Listing found = Plain::list(toStd(dir.path()));
        QCOMPARE(found.files, std::vector<std::string>{toStd(dir.filePath("seen.jsonl"))});
        QCOMPARE(found.directories, std::vector<std::string>{toStd(dir.filePath("folder"))});
        QCOMPARE(found.links, std::vector<std::string>{toStd(dir.filePath("link"))});
        QVERIFY(found.complete);
        QVERIFY(Plain::list(toStd(dir.filePath("none"))).files.empty());
        QVERIFY(Plain::list(toStd(dir.filePath("none"))).complete);
        QVERIFY(!Plain::list(toStd(dir.filePath("seen.jsonl"))).complete);
        QVERIFY(Plain::fileSize(toStd(dir.filePath("none"))) == std::int64_t{0});
        QVERIFY(Plain::fileSize(toStd(dir.filePath("seen.jsonl"))) == std::int64_t{1});
    }

    // What can't be looked at is not the same as what isn't there.
    void tellsTheUnreadableFromTheAbsent() {
        if (geteuid() == 0)
            QSKIP("nothing is closed to root");
        const QTemporaryDir dir;
        write(dir.filePath("closed/inner/s.jsonl"), "x");
        QVERIFY(QDir(dir.path()).mkpath("seen"));
        QVERIFY(QFile::link(dir.filePath("gone"), dir.filePath("seen/dangling")));
        QVERIFY(Plain::list(toStd(dir.filePath("seen"))).complete);
        QVERIFY(QFile::link(dir.filePath("closed/inner"), dir.filePath("seen/link")));
        QVERIFY(Plain::list(toStd(dir.filePath("seen"))).complete);
        QVERIFY(QFile::setPermissions(dir.filePath("closed"), QFile::Permissions()));
        const bool complete = Plain::list(toStd(dir.filePath("seen"))).complete;
        const std::optional<std::int64_t> size = Plain::fileSize(toStd(dir.filePath("closed/inner/s.jsonl")));
        QVERIFY(QFile::setPermissions(dir.filePath("closed"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(!complete);
        QVERIFY(!size);
    }

    void readsLinesOfAnyLength() {
        std::string line;
        std::int64_t length = 0;
        // Around the size of the pieces it reads in, and of the longest line.
        for (const std::size_t size : {std::size_t{0}, std::size_t{16382}, std::size_t{16383}, std::size_t{16384},
                                       std::size_t{40000}, Plain::MaxLine}) {
            std::istringstream file(std::string(size, 'x') + "\nnext\npart");
            QVERIFY(Plain::nextLine(file, line, length) == Plain::Line::Complete);
            QCOMPARE(line, std::string(size, 'x'));
            QCOMPARE(length, static_cast<std::int64_t>(size) + 1);
            QVERIFY(Plain::nextLine(file, line, length) == Plain::Line::Complete);
            QCOMPARE(line, std::string("next"));
            QVERIFY(Plain::nextLine(file, line, length) == Plain::Line::Partial);
            QCOMPARE(length, std::int64_t{4});
        }
        std::istringstream big(std::string(Plain::MaxLine * 2, 'x') + "\nnext\n");
        QVERIFY(Plain::nextLine(big, line, length) == Plain::Line::Oversize);
        QCOMPARE(length, static_cast<std::int64_t>(Plain::MaxLine * 2) + 1);
        QVERIFY(line.size() < Plain::MaxLine + 20000);
        QVERIFY(Plain::nextLine(big, line, length) == Plain::Line::Complete);
        QCOMPARE(line, std::string("next"));
        QVERIFY(Plain::nextLine(big, line, length) == Plain::Line::End);

        FailingDisk disk("whole\nhalf");
        std::istream failing(&disk);
        QVERIFY(Plain::nextLine(failing, line, length) == Plain::Line::Complete);
        QVERIFY(Plain::nextLine(failing, line, length) == Plain::Line::Unreadable);
    }

    // A transcript with more responses than a batch takes: none is lost, and
    // the copies of one response stay together.
    void scansALongTranscriptInBatches() {
        const QTemporaryDir dir;
        QByteArray text;
        for (int i = 0; i < 1999; ++i)
            text += assistantLine(QString("msg_%1").arg(i), "2026-11-27T10:00:00.000Z", 1);
        for (int copy = 1; copy <= 3; ++copy)
            text += assistantLine("msg_copied", "2026-11-27T10:00:00.000Z", copy);
        text += QByteArray(static_cast<qsizetype>(Plain::MaxLine) + 1, 'x') + "\n";
        text += assistantLine("msg_last", "2026-11-27T10:00:00.000Z", 1);
        write(dir.filePath("projects/-work-app/s1.jsonl"), text);
        Scanner scanner(toStd(dir.filePath("projects")));
        UsageCursor cursor;
        std::vector<ScanBatch> batches;
        const BatchSink sink = [&batches](const ScanBatch &batch) {
            batches.push_back(batch);
            return static_cast<int>(batch.messages.size());
        };
        const ScanResult result = scanner.scanAll(cursor, sink);
        QCOMPARE(batches.size(), std::size_t{2});
        QCOMPARE(batches[0].messages.size(), std::size_t{2002});
        QCOMPARE(batches[0].messages.back().tokens.output, std::int64_t{3});
        // Up to the next response, past the long line before it.
        QVERIFY(batches[0].offset > batches[0].ends.back() + static_cast<std::int64_t>(Plain::MaxLine));
        QCOMPARE(batches[1].messages.size(), std::size_t{1});
        QCOMPARE(batches[1].messages.front().project, std::string("/work/app"));
        QCOMPARE(result.messages, 2003);
        QCOMPARE(result.files, 1);
        QCOMPARE(result.bytes, static_cast<std::int64_t>(text.size()));
        QCOMPARE(batches[1].offset, static_cast<std::int64_t>(text.size()));

        // A second batch that is refused leaves the first one read.
        batches.clear();
        cursor = {};
        const BatchSink once = [&batches, &sink](const ScanBatch &batch) { return batches.empty() ? sink(batch) : -1; };
        QVERIFY(scanner.scanAll(cursor, once).failed);
        QCOMPARE(cursor.positions.begin()->second, batches[0].offset);
        QCOMPARE(scanner.scanAll(cursor, sink).messages, 1);
    }

    void prefersIterationsOverZeroTopLevel() {
        Message m;
        QVERIFY(Scanner::parseLine(
            assistantLine("msg_2", "2026-11-27T10:00:00.000Z", 1306, "/w", "claude-opus-5-5", true).toStdString(), m));
        QCOMPARE(m.tokens.output, 1306);
        QCOMPARE(m.tokens.cacheWrite1h, 200);
    }

    void skipsSyntheticAndUserLines() {
        Message m;
        QVERIFY(!Scanner::parseLine(
            assistantLine("msg_3", "2026-11-27T10:00:00.000Z", 5, "/w", "<synthetic>").toStdString(), m));
        QVERIFY(!Scanner::parseLine("{\"type\":\"user\",\"message\":{\"content\":\"hi\"}}", m));
    }

    void chargesWorktreesToTheirProject() {
        QCOMPARE(Scanner::canonicalProject("/home/me/app/.claude/worktrees/spike"), QString("/home/me/app"));
        QCOMPARE(Scanner::canonicalProject("/home/me/app/"), QString("/home/me/app"));
    }

    // Report::find cleans paths without QDir, which the domain doesn't use.
    void findsProjectsLikeQDirCleansPaths() {
        ProjectUsage app;
        app.path = "/work/app";
        Report report;
        report.projects = {app};
        const QStringList directories{"/work/app",          "/work/app/src", "/work//app/./src/..", "/work/app/",
                                      "/work/other/../app", "/work/app/..",  "/work/apple",         "/../work/app"};
        for (const QString &directory : directories) {
            const QString clean = QDir::cleanPath(directory);
            const bool inside = clean == "/work/app" || clean.startsWith("/work/app/");
            QVERIFY2((report.find(toStd(directory)) != nullptr) == inside, qPrintable(directory));
        }
    }

    void scansIncrementallyAndDeduplicates() {
        const QTemporaryDir dir;
        const QString projects = dir.filePath("projects");
        const QString file = projects + "/-work-app/s1.jsonl";
        // Claude Code writes a streamed response more than once; one row counts.
        write(file, assistantLine("msg_a", "2026-11-27T10:00:00.000Z", 100)
                        + assistantLine("msg_a", "2026-11-27T10:00:00.000Z", 100)
                        + assistantLine("msg_b", "2026-11-27T10:01:00.000Z", 50));
        SqliteStore store(dir.filePath("allot.db"));
        QVERIFY(store.ok());
        Scan scanner(store, projects);
        scanner.scanAll();
        QSqlQuery q(store.db());
        q.exec("SELECT COUNT(*), SUM(output), MIN(project) FROM messages");
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 2);
        QCOMPARE(q.value(1).toLongLong(), 150);
        QCOMPARE(q.value(2).toString(), QString("/work/app"));

        // Only the appended line is read next time, and a half-written line waits.
        // A half-written line. Built without a raw literal: moc loses its place at a raw
        // string with an unbalanced quote and drops the slots after it.
        QByteArray half = "{'type':'assist";
        half.replace('\'', '"');
        write(file, assistantLine("msg_c", "2026-11-27T10:02:00.000Z", 7) + half, true);
        const ScanResult second = scanner.scanAll();
        QCOMPARE(second.messages, 1);
        q.exec("SELECT COUNT(*) FROM messages");
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 3);
    }

    void subagentTranscriptsBelongToTheProject() {
        const QTemporaryDir dir;
        const QString projects = dir.filePath("projects");
        write(projects + "/-work-app/s1.jsonl", assistantLine("msg_main", "2026-11-27T10:00:00.000Z", 1));
        write(projects + "/-work-app/s1/subagents/agent-1.jsonl",
              assistantLine("msg_sub", "2026-11-27T10:00:00.000Z", 2));
        SqliteStore store(dir.filePath("allot.db"));
        Scan(store, projects).scanAll();
        QSqlQuery q(store.db());
        q.exec("SELECT COUNT(DISTINCT project), COUNT(*) FROM messages");
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 1);
        QCOMPARE(q.value(1).toInt(), 2);
    }

    void folderKeyEncodesLikeClaudeCode() {
        QCOMPARE(Scanner::folderKey("/home/u/code/app"), QString("-home-u-code-app"));
        QCOMPARE(Scanner::folderKey("/home/u/my.app"), QString("-home-u-my-app"));
        QCOMPARE(Scanner::folderKey("/home/u/my_app"), QString("-home-u-my-app"));
        QCOMPARE(Scanner::folderKey("/home/u/my app"), QString("-home-u-my-app"));
        QCOMPARE(Scanner::folderKey("/home/u/caf\u00e9"), QString("-home-u-caf-"));
        QCOMPARE(Scanner::folderKey("/home/u/x\U0001F600"), QString("-home-u-x--"));
        QVERIFY(Scanner::pathFitsFolder("/home/u/my.app", "-home-u-my-app"));
        QVERIFY(!Scanner::pathFitsFolder("/home/u", "-home-u-my-app"));
        // A worktree session belongs to the project, though its folder is the worktree's.
        QVERIFY(Scanner::pathFitsFolder("/home/u/app", "-home-u-app--claude-worktrees-spike"));
    }

    void transcriptFolderDashes_data() {
        QTest::addColumn<QString>("existing");
        QTest::addColumn<QString>("cwd");
        QTest::addColumn<QString>("expected");
        QTest::newRow("on disk") << "checkout-folder" << "" << "checkout-folder";
        QTest::newRow("missing") << "checkout" << "" << "checkout/folder";
        QTest::newRow("cwd wins") << "checkout-folder" << "checkout/folder" << "checkout/folder";
    }

    void transcriptFolderDashes() {
        QFETCH(const QString, existing);
        QFETCH(const QString, cwd);
        QFETCH(const QString, expected);
        const QTemporaryDir dir(QDir::tempPath() + "/XXXXXX");
        QVERIFY(dir.isValid());
        const QString work = dir.filePath("work/");
        QVERIFY(QDir().mkpath(work + "checkout"));  // A shorter match must not win.
        QVERIFY(QDir().mkpath(work + existing));
        const QString projects = dir.filePath("projects");
        const std::string folder = Scanner::folderKey((work + "checkout-folder").toStdString());
        QJsonObject line = QJsonDocument::fromJson(assistantLine("msg_1", "2026-11-27T10:00:00.000Z", 1)).object();
        if (cwd.isEmpty())
            line.remove("cwd");
        else
            line.insert("cwd", work + cwd);
        write(projects + "/" + QString::fromStdString(folder) + "/s1.jsonl",
              QJsonDocument(line).toJson(QJsonDocument::Compact) + "\n");
        SqliteStore store(dir.filePath("allot.db"));
        Scan(store, projects).scanAll();
        const auto totals = store.projectTotals("claude");
        QCOMPARE(totals.size(), std::size_t(1));
        QCOMPARE(totals.front().project, (work + expected).toStdString());
        QVERIFY(Scanner::pathFitsFolder(totals.front().project, folder));
    }

    void cwdAfterFolderChange_data() {
        QTest::addColumn<bool>("created");
        QTest::newRow("created") << true;
        QTest::newRow("removed") << false;
    }

    void cwdAfterFolderChange() {
        QFETCH(const bool, created);
        const QTemporaryDir dir(QDir::tempPath() + "/XXXXXX");
        QVERIFY(dir.isValid());
        const QString dashed = dir.filePath("work/checkout-folder");
        const QString split = dir.filePath("work/checkout/folder");
        QVERIFY(QDir().mkpath(split));
        if (!created)
            QVERIFY(QDir().mkpath(dashed));
        const QString projects = dir.filePath("projects");
        const std::string folder = Scanner::folderKey(toStd(dashed));
        const QString file = projects + "/" + toQt(folder) + "/s1.jsonl";
        const QString db = dir.filePath("allot.db");
        QJsonObject first = QJsonDocument::fromJson(assistantLine("first", "2026-11-27T10:00:00.000Z", 7)).object();
        first.remove("cwd");
        write(file, QJsonDocument(first).toJson(QJsonDocument::Compact) + "\n");
        {
            SqliteStore store(db);
            QCOMPARE(Scan(store, projects).scanAll().messages, 1);
            QCOMPARE(store.projectTotals("claude").front().project, toStd(created ? split : dashed));
            QVERIFY(store.projectFolders("claude").empty());
        }
        QVERIFY(created ? QDir().mkpath(dashed) : QDir().rmdir(dashed));
        const QString cwd = created ? dashed : split;
        write(file, assistantLine("second", "2026-11-27T10:01:00.000Z", 11, cwd), true);
        SqliteStore store(db);
        for (int pass = 0; pass < 2; ++pass) {
            const ScanResult result = Scan(store, projects).scanAll();
            QVERIFY(!result.failed);
            QCOMPARE(result.messages, pass == 0 ? 1 : 0);
            QCOMPARE(store.projectFolders("claude").at(folder), toStd(cwd));
            const auto totals = store.projectTotals("claude");
            QCOMPARE(totals.size(), std::size_t{1});
            QCOMPARE(totals.front().project, toStd(cwd));
            QCOMPARE(totals.front().tokens.input, 20);
            QCOMPARE(totals.front().tokens.output, 18);
        }
    }

    void replayKeepsTheRecordedAccountWhenTheFolderResolves() {
        const QTemporaryDir dir;
        SqliteStore store(dir.filePath("allot.db"));
        ScanBatch batch;
        batch.provider = "claude";
        batch.path = "/projects/-work-app-one/s.jsonl";
        batch.provisionalFolder = "-work-app-one";
        Message message;
        message.id = "first";
        message.project = "/work/app/one";
        message.ts = 1;
        batch.messages = {message};
        QCOMPARE(store.commit(batch), 1);
        batch.messages.front().recordedAccount = "work";
        QCOMPARE(store.commit(batch), 1);
        batch.messages.clear();
        batch.projects = {{batch.provisionalFolder, "/work/app-one", {}}};
        batch.provisionalFolder.clear();
        QCOMPARE(store.commit(batch), 0);
        const auto rows = store.messages("claude", 0);
        QCOMPARE(rows.size(), std::size_t{1});
        QCOMPARE(rows.front().project, std::string("/work/app-one"));
        QCOMPARE(rows.front().recordedAccount.value_or(""), std::string("work"));
    }

    void cwdDoesNotMoveAnotherFoldersWorktree_data() {
        QTest::addColumn<bool>("upgrade");
        QTest::newRow("current") << false;
        QTest::newRow("v14") << true;
    }

    void cwdDoesNotMoveAnotherFoldersWorktree() {
        QFETCH(const bool, upgrade);
        const QTemporaryDir dir(QDir::tempPath() + "/XXXXXX");
        const QString projects = dir.filePath("projects");
        const QString split = dir.filePath("work/checkout/folder");
        const QString dashed = dir.filePath("work/checkout-folder");
        const QString tree = split + "/.claude/worktrees/spike";
        const auto transcript = [&projects](const QString &path) {
            return projects + "/" + toQt(Scanner::folderKey(toStd(path))) + "/s.jsonl";
        };
        write(transcript(tree), assistantLine("tree", "2026-11-27T10:00:00.000Z", 1, tree));
        write(transcript(split), assistantLine("guess", "2026-11-27T10:01:00.000Z", 2, ""));
        const QString db = dir.filePath("allot.db");
        const auto end = QFileInfo(transcript(split)).size();
        {
            SqliteStore store(db);
            QCOMPARE(Scan(store, projects).scanAll().messages, 2);
            QCOMPARE(store.projectTotals("claude").size(), std::size_t{1});
            QCOMPARE(store.offset(toStd(transcript(split))), end);
            QCOMPARE(store.projectFolders("claude").size(), std::size_t{1});
            if (upgrade) {
                QSqlQuery q(store.db());
                QVERIFY(q.exec("ALTER TABLE limits DROP COLUMN resets_at"));
                QVERIFY(q.exec("DROP INDEX messages_provisional"));
                QVERIFY(q.exec("ALTER TABLE messages DROP COLUMN provisional_folder"));
                QVERIFY(q.exec("PRAGMA user_version=14"));
            }
        }
        SqliteStore store(db);
        QVERIFY2(store.ok(), qPrintable(store.error()));
        QCOMPARE(store.offset(toStd(transcript(split))), upgrade ? 0 : end);
        QCOMPARE(store.offset(toStd(transcript(tree))), QFileInfo(transcript(tree)).size());
        QCOMPARE(store.messages("claude", 0).size(), std::size_t{2});
        write(transcript(split), assistantLine("cwd", "2026-11-27T10:02:00.000Z", 4, dashed), true);
        for (int pass = 0; pass < 2; ++pass) {
            const ScanResult result = Scan(store, projects).scanAll();
            QVERIFY(!result.failed);
            QCOMPARE(result.messages, pass == 0 ? (upgrade ? 2 : 1) : 0);
            QCOMPARE(store.messages("claude", 0).size(), std::size_t{3});
            const auto totals = store.projectTotals("claude");
            QCOMPARE(totals.size(), std::size_t{2});
            for (const auto &total : totals) {
                const bool worktree = total.project == toStd(split);
                QVERIFY(worktree || total.project == toStd(dashed));
                QCOMPARE(total.tokens.input, worktree ? 10 : 20);
                QCOMPARE(total.tokens.output, worktree ? 1 : 6);
            }
        }
    }

    void sessionThatChangedDirectoryStaysWithItsLaunchDirectory() {
        const QTemporaryDir dir;
        const QString projects = dir.filePath("projects");
        // The session was launched in /home/u/code/app and cd'd to the parent first.
        const QString main = projects + "/-home-u-code-app/s1.jsonl";
        write(main, assistantLine("msg_up", "2026-11-27T10:00:00.000Z", 1, "/home/u/code")
                        + assistantLine("msg_back", "2026-11-27T10:01:00.000Z", 2, "/home/u/code/app"));
        write(projects + "/-home-u-code-app/s1/subagents/agent-1.jsonl",
              assistantLine("msg_sub", "2026-11-27T10:02:00.000Z", 4, "/home/u/code"));
        SqliteStore store(dir.filePath("allot.db"));
        Scan(store, projects).scanAll();
        QSqlQuery q(store.db());
        q.exec("SELECT DISTINCT project FROM messages");
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QString("/home/u/code/app"));
        QVERIFY(!q.next());
        QCOMPARE(store.projectFolders("claude").at("-home-u-code-app"), std::string("/home/u/code/app"));
    }

    void folderWithNoMatchingDirectoryIsNotChargedToAParent() {
        const QTemporaryDir dir;
        const QString projects = dir.filePath("projects");
        write(projects + "/-home-u-gone/s1.jsonl", assistantLine("msg_1", "2026-11-27T10:00:00.000Z", 1, "/home/u"));
        SqliteStore store(dir.filePath("allot.db"));
        Scan(store, projects).scanAll();
        QCOMPARE(store.projectFolders("claude").size(), std::size_t(0));
        QCOMPARE(store.projectTotals("claude").front().project, std::string("/home/u/gone"));
    }

    void foldersStoredUnderTheWrongPathAreRepaired() {
        const QTemporaryDir dir;
        const QString projects = dir.filePath("projects");
        write(projects + "/-home-u-code-app/s1.jsonl",
              assistantLine("msg_a", "2026-11-27T10:00:00.000Z", 1, "/home/u/code")
                  + assistantLine("msg_b", "2026-11-27T10:01:00.000Z", 2, "/home/u/code/app"));
        write(projects + "/-home-u-code-app/s1/subagents/agent-1.jsonl",
              assistantLine("msg_c", "2026-11-27T10:02:00.000Z", 4, "/home/u/code"));
        write(projects + "/-home-u-code/s2.jsonl",
              assistantLine("msg_d", "2026-11-27T10:03:00.000Z", 8, "/home/u/code"));
        SqliteStore store(dir.filePath("allot.db"));
        Scan scanner(store, projects);
        scanner.scanAll();
        // What the older version stored: the launch folder charged to its parent.
        QSqlQuery q(store.db());
        QVERIFY(q.exec("UPDATE projects SET path = '/home/u/code' WHERE key = '-home-u-code-app'"));
        QVERIFY(q.exec("UPDATE messages SET project = '/home/u/code' WHERE id IN ('msg_a', 'msg_b', 'msg_c')"));

        // The parent holds a share inflated by the child's rows, and another provider holds its own.
        WindowShares inflated;
        inflated.start = 1'000'000;
        inflated.projects["/home/u/code"].percent = 12;
        QVERIFY(!store.saveShares("claude", "main", "weekly", inflated).failed);
        QVERIFY(!store.saveShares("other", "main", "weekly", inflated).failed);
        QCOMPARE(store.loadShares("claude", "main", "weekly").projects.at("/home/u/code").percent, 12.0);

        for (int pass = 0; pass < 2; ++pass) {  // the second pass changes nothing
            const ScanResult result = scanner.scanAll();
            QCOMPARE(result.files, pass == 0 ? 2 : 0);
            QVERIFY(q.exec("SELECT project, COUNT(*) FROM messages GROUP BY project ORDER BY project"));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toString(), QString("/home/u/code"));
            QCOMPARE(q.value(1).toInt(), 1);  // the other folder's own message
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toString(), QString("/home/u/code/app"));
            QCOMPARE(q.value(1).toInt(), 3);
            QCOMPARE(store.projectFolders("claude").at("-home-u-code-app"), std::string("/home/u/code/app"));
        }
        // The repair dropped the held shares, so the next report rebuilds them from the
        // corrected rows (and a smaller share can be held again); the other provider's stay.
        QVERIFY(store.loadShares("claude", "main", "weekly").projects.empty());
        QCOMPARE(store.loadShares("other", "main", "weekly").projects.at("/home/u/code").percent, 12.0);
        // A report that loaded its shares before the repair can't save them after it.
        WindowShares stale = store.loadShares("claude", "main", "weekly");
        stale.generation -= 1;
        stale.start = 1'000'000;
        stale.projects["/home/u/code"].percent = 12;
        QVERIFY(!store.saveShares("claude", "main", "weekly", stale).failed);
        QVERIFY(store.loadShares("claude", "main", "weekly").projects.empty());
        WindowShares rebuilt = store.loadShares("claude", "main", "weekly");
        rebuilt.start = 1'000'000;
        rebuilt.projects["/home/u/code"].percent = 3;
        rebuilt.projects["/home/u/code/app"].percent = 9;
        const WindowShares held = store.saveShares("claude", "main", "weekly", rebuilt);
        QCOMPARE(held.projects.at("/home/u/code").percent, 3.0);
        QCOMPARE(held.projects.at("/home/u/code/app").percent, 9.0);
        const WindowShares reloaded = store.loadShares("claude", "main", "weekly");  // it was stored
        QCOMPARE(reloaded.projects.at("/home/u/code").percent, 3.0);
        QCOMPARE(reloaded.projects.at("/home/u/code/app").percent, 9.0);
    }

    void aFolderWithAnUnreadableFileStaysSuspectUntilItIsRepaired() {
        const QTemporaryDir dir;
        const QString projects = dir.filePath("projects");
        const QString first = projects + "/-home-u-code-app/s1.jsonl";
        const QString second = projects + "/-home-u-code-app/s2.jsonl";
        write(first, assistantLine("msg_a", "2026-11-27T10:00:00.000Z", 1, "/home/u/code/app"));
        write(second, assistantLine("msg_b", "2026-11-27T10:01:00.000Z", 2, "/home/u/code/app"));
        SqliteStore store(dir.filePath("allot.db"));
        Scan scanner(store, projects);
        scanner.scanAll();
        QSqlQuery q(store.db());
        QVERIFY(q.exec("UPDATE projects SET path = '/home/u/code' WHERE key = '-home-u-code-app'"));
        QVERIFY(q.exec("UPDATE messages SET project = '/home/u/code'"));

        QVERIFY(QFile::setPermissions(first, QFileDevice::Permissions()));
        scanner.scanAll();
        // Unreadable (skip the check where permissions do not bind, e.g. as root).
        if (!QFile(first).open(QIODevice::ReadOnly)) {
            QCOMPARE(store.projectFolders("claude").at("-home-u-code-app"), std::string("/home/u/code"));
            QVERIFY(QFile::setPermissions(first, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
            scanner.scanAll();
        }
        QVERIFY(q.exec("SELECT COUNT(*) FROM messages WHERE project = '/home/u/code/app'"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 2);
        QCOMPARE(store.projectFolders("claude").at("-home-u-code-app"), std::string("/home/u/code/app"));
    }

    void nnlsSolvesAndStaysNonNegative() {
        const std::vector<double> x = Calibration::nnls({{1, 0}, {0, 1}, {1, 1}}, {2, 3, 5});
        QVERIFY(qAbs(x[0] - 2) < 1e-6);
        QVERIFY(qAbs(x[1] - 3) < 1e-6);
        const std::vector<double> clamped = Calibration::nnls({{1}, {1}}, {-1, -2});
        QCOMPARE(clamped[0], 0.0);
    }

    // Synthetic history on a known scale (opus 2e-6 points per unit, so
    // sonnet at its 3:5 price ratio is 1.2e-6). The fit must recover it, and
    // a step inflated by usage from elsewhere must be dropped rather than
    // bend the fit.
    void calibrationRecoversTheScale() {
        std::vector<Sample> samples;
        std::vector<Reading> readings;
        samples.reserve(40);
        readings.reserve(20);
        double percent = 0;
        const std::int64_t reset = 200 * Hour;
        std::int64_t t = reset - (7LL * 24 * Hour);  // The window opens at 0%.
        for (int step = 0; step < 20; ++step) {
            const double opus = 300000 + (50000.0 * (step % 4));
            const double sonnet = 200000 + (90000.0 * (step % 3));
            samples.push_back({t + (Hour / 4), "opus", opus});
            samples.push_back({t + (Hour / 2), "sonnet", sonnet});
            percent += (2e-6 * opus) + (1.2e-6 * sonnet) + (step == 7 ? 5.0 : 0.0);
            t += Hour;
            readings.push_back(reading(t, "weekly", percent, reset, "statusline"));
        }
        const Fit fit = Calibration::fit(claudeWindow("weekly"), Claude.prices, readings, samples, 0.5);
        QVERIFY(fit.calibrated);
        QCOMPARE(fit.outliers, 1);
        QVERIFY2(qAbs(fit.perUnit.at("opus") - 2e-6) < 2e-8, qPrintable(QString::number(fit.perUnit.at("opus"))));
        QVERIFY(qAbs(fit.perUnit.at("sonnet") - 1.2e-6) < 2e-8);
        QVERIFY(fit.percentFor("haiku", 1e6, Claude.prices) > 0);
    }

    // Anthropic changes the allotment between weeks, so last week's rate
    // (here three times this week's) must not leak into this week's fit.
    void calibrationUsesOnlyTheCurrentWeek() {
        const std::int64_t week = 7LL * 24 * Hour;
        const std::int64_t reset = 400 * Hour;
        std::vector<Sample> samples;
        std::vector<Reading> readings;
        for (int w = 0; w < 2; ++w) {
            const std::int64_t base = reset - ((1 - w) * week) - week;  // window start
            const double rate = w == 0 ? 6e-6 : 2e-6;
            double percent = 0;
            for (int i = 0; i < 8; ++i) {
                samples.push_back({base + (i * Hour) + (Hour / 2), "opus", 500000});
                percent += rate * 500000;
                readings.push_back(
                    reading(base + ((i + 1) * Hour), "weekly", percent, reset - ((1 - w) * week), "statusline"));
            }
        }
        const Fit fit = Calibration::fit(claudeWindow("weekly"), Claude.prices, readings, samples, 0.5);
        QVERIFY(fit.calibrated);
        QVERIFY2(qAbs(fit.perUnit.at("opus") - 2e-6) < 1e-8, qPrintable(QString::number(fit.perUnit.at("opus"))));
    }

    // A session's status line repeats its own last header, which can be
    // older and lower than another session's: only new highs make steps.
    void stepsIgnoreStaleReadings() {
        const std::int64_t reset = 1000 * Hour;
        const std::vector<Reading> readings{reading(10 * Hour, "session", 10, reset, "statusline"),
                                            reading(11 * Hour, "session", 9, reset, "statusline"),
                                            reading(12 * Hour, "session", 11, reset, "statusline"),
                                            reading(13 * Hour, "session", 10, reset, "statusline"),
                                            reading(14 * Hour, "session", 12, reset, "statusline")};
        const auto steps = Calibration::steps(readings, 1.0, Week);
        QCOMPARE(steps.size(), 2);
        QCOMPARE(steps[0].from, 10 * Hour);
        QCOMPARE(steps[0].to, 12 * Hour);
        QCOMPARE(steps[1].delta, 1.0);
    }

    // A window's first reading is a step from 0% at its reset.
    void stepsStartAtTheReset() {
        const std::int64_t reset = 300 * Hour;
        const auto steps = Calibration::steps({reading(200 * Hour, "weekly", 40, reset, "omarchy")}, 1.0, Week);
        QCOMPARE(steps.size(), 1);
        QCOMPARE(steps[0].from, reset - (7LL * 24 * Hour));
        QCOMPARE(steps[0].delta, 40.0);
    }

    // Readings are outside data. Numbers that can't be real never reach the
    // two contract checks in steps(): they are skipped, and the rest still
    // make their steps.
    void stepsSkipReadingsWithImpossibleNumbers() {
        const std::int64_t reset = 1000 * Hour;
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        const std::int64_t min = std::numeric_limits<std::int64_t>::min();
        const std::int64_t max = std::numeric_limits<std::int64_t>::max();
        const std::vector<Reading> readings{reading(10 * Hour, "session", 10, reset, "statusline"),
                                            reading(11 * Hour, "session", nan, reset, "statusline"),
                                            reading(11 * Hour, "session", inf, reset, "statusline"),
                                            reading(11 * Hour, "session", -inf, reset, "statusline"),
                                            reading(min, "session", 50, reset, "statusline"),
                                            reading(max, "session", 60, reset, "statusline"),
                                            reading(11 * Hour, "session", 50, min, "statusline"),
                                            reading(11 * Hour, "session", 60, max, "statusline"),
                                            reading(12 * Hour, "session", 11, reset, "statusline")};
        const auto steps = Calibration::steps(readings, 1.0, Week);
        QCOMPARE(steps.size(), 1);
        QCOMPARE(steps[0].from, 10 * Hour);
        QCOMPARE(steps[0].to, 12 * Hour);
        QCOMPARE(steps[0].delta, 1.0);
    }

    // The clock can move backwards: readings stamped out of order, or before
    // their window began, are sorted and anchored, and no step ends before it
    // began.
    void stepsSurviveAClockThatWentBackwards() {
        const std::int64_t reset = 1000 * Hour;
        const std::vector<Reading> readings{reading(14 * Hour, "session", 12, reset, "statusline"),
                                            reading(10 * Hour, "session", 10, reset, "statusline"),
                                            reading(12 * Hour, "session", 11, reset, "statusline"),
                                            reading(0, "session", 5, reset, "statusline"),
                                            reading(reset - Week - Hour, "session", 20, reset, "statusline")};
        for (const Calibration::Step &step : Calibration::steps(readings, 1.0, Week)) {
            QVERIFY(step.delta > 0);
            QVERIFY(step.to >= step.from);
        }
        // A reading that predates its own window starts one, instead of being a step.
        const auto early = Calibration::steps({reading(1 * Hour, "weekly", 40, reset, "omarchy")}, 1.0, Week);
        QCOMPARE(early.size(), 0);
        // An unknown reset (0) is not a window with a start before the epoch.
        QCOMPARE(Calibration::steps({reading(5 * Hour, "weekly", 40, 0, "omarchy")}, 1.0, Week).size(), 0);
        // A step threshold at or below zero cannot make a step that doesn't climb.
        for (const double minStep : {0.0, -5.0, std::numeric_limits<double>::quiet_NaN()})
            for (const Calibration::Step &step : Calibration::steps(readings, minStep, Week))
                QVERIFY(step.delta > 0);
    }

    // A status line sometimes reports a reading dated before the window it
    // names began: a week-old 17% claiming this week's reset. It is not this
    // week's usage. Taken as an anchor it would hide every real reading below
    // 17%, and the whole climb to it would be one step over last week's usage.
    void readingsFromBeforeTheirWindowDoNotAnchorIt() {
        const std::int64_t reset = 1000 * Hour;
        const std::int64_t start = reset - Week;
        const std::vector<Reading> readings{
            reading(start - (3LL * 24 * Hour), "weekly", 17, reset, "statusline"),
            reading(start + Hour, "weekly", 1, reset, "statusline"),
            reading(start + (2 * Hour), "weekly", 2, reset, "statusline"),
            reading(start + (3 * Hour), "weekly", 3, reset, "statusline"),
        };
        const auto steps = Calibration::steps(readings, 1.0, Week);
        QCOMPARE(steps.size(), 3);
        QCOMPARE(steps[0].from, start);
        QCOMPARE(steps[2].to, start + (3 * Hour));
        // Two hours early is a source disagreeing about the reset, not a foreign reading.
        const auto close = Calibration::credible({reading(start - Hour, "weekly", 0, reset, "omarchy"),
                                                  reading(start + Hour, "weekly", 1, reset, "omarchy")},
                                                 Week);
        QCOMPARE(close.size(), 2);
        // A limit message is a fact and is kept wherever it falls.
        const auto hit = Calibration::credible({reading(start - (3LL * 24 * Hour), "weekly", 100, reset, "limit"),
                                                reading(start + Hour, "weekly", 1, reset, "omarchy")},
                                               Week);
        QCOMPARE(hit.size(), 2);
    }

    // A status line that woke after hours idle was dated by the session's
    // last response, putting the plan's level of now into the past. A
    // reading the plan's own record contradicts a moment later is set aside
    // on that record alone; a session's reading needs three, and a plan
    // reading is never set aside by sessions' lower ones.
    void aBackdatedReadingTheAccountsRecordContradictsIsSetAside() {
        const std::int64_t reset = 1000 * Hour;
        const std::int64_t t = reset - Week + (10 * Hour);
        const auto from = [&](std::int64_t ts, double percent, const char *session, const char *source) {
            Reading r = reading(ts, "weekly", percent, reset, source);
            r.session = session;
            return r;
        };
        const std::vector<Reading> readings{from(t, 35, "", "omarchy"), from(t + Minute, 62, "x", "statusline"),
                                            from(t + (10 * Minute), 35, "", "omarchy"),
                                            from(t + (20 * Hour), 62, "", "omarchy")};
        const auto kept = Calibration::credible(readings, Week);
        QCOMPARE(kept.size(), std::size_t(3));
        for (const Reading &r : kept)
            QVERIFY(r.session.empty());
        // A real step: the plan record agrees a moment later.
        std::vector<Reading> real = readings;
        real[2].percent = 62;
        QCOMPARE(Calibration::credible(real, Week).size(), real.size());
        // The order the readings arrive in changes nothing, equal times included.
        std::vector<Reading> sameInstant{from(t, 62, "x", "statusline"), from(t, 35, "", "omarchy")};
        QCOMPARE(Calibration::credible(sameInstant, Week).size(), std::size_t(1));
        std::reverse(sameInstant.begin(), sameInstant.end());
        QCOMPARE(Calibration::credible(sameInstant, Week).size(), std::size_t(1));
        // Readings that can't all be true leave one out: with another session's
        // lower reading in the plan's place, the two disagree and one goes.
        std::vector<Reading> sessionsOnly = readings;
        sessionsOnly[2].session = "y";
        sessionsOnly[2].source = "statusline";
        QCOMPARE(Calibration::credible(sessionsOnly, Week).size(), sessionsOnly.size() - 1);
        // The plan's own reading stays when a session's, just after, is lower.
        const auto plan =
            Calibration::credible({from(t, 50, "", "omarchy"), from(t + (5 * Minute), 30, "x", "statusline")}, Week);
        QCOMPARE(plan.size(), std::size_t(1));
        QVERIFY(plan.front().session.empty());
    }

    // One session once reported 12% while four others, a minute later, said 7%
    // and kept saying it for hours. Readings only ever rise, so that one
    // reading would have been the level until the plan really reached 12%,
    // swallowing every step between.
    void aReadingEveryoneElseContradictsIsSetAside() {
        const std::int64_t reset = 1000 * Hour;
        const std::int64_t t = reset - Week + (10 * Hour);
        const auto from = [&](std::int64_t ts, double percent, const char *session) {
            Reading r = reading(ts, "weekly", percent, reset, "statusline");
            r.session = session;
            return r;
        };
        const std::vector<Reading> readings{from(t, 7, "a"),
                                            from(t + Minute, 12, "spike"),
                                            from(t + (2 * Minute), 7, "b"),
                                            from(t + (3 * Minute), 7, "c"),
                                            from(t + (4 * Minute), 7, "d"),
                                            from(t + Hour, 8, "a"),
                                            from(t + (2 * Hour), 9, "b")};
        const auto steps = Calibration::steps(readings, 1.0, Week);
        QCOMPARE(steps.size(), 3);  // to 7, then 8, then 9
        QCOMPARE(steps[1].delta, 1.0);
        // The same readings with the others agreeing on 12 are a real rise.
        std::vector<Reading> real = readings;
        for (std::size_t i = 2; i < 5; ++i)
            real[i].percent = 12;
        real[5].percent = 13;
        real[6].percent = 14;
        QCOMPARE(Calibration::credible(real, Week).size(), real.size());
        // Even two readings below are a glitch's undoing, for the later ones
        // agree with them; a gap of two points is a lag, not a glitch.
        std::vector<Reading> two = readings;
        two.erase(two.begin() + 4);
        QCOMPARE(Calibration::credible(two, Week).size(), two.size() - 1);
        std::vector<Reading> near = readings;
        near[1].percent = 9;
        QCOMPARE(Calibration::credible(near, Week).size(), near.size());
        // The span that limits a contradiction doesn't limit the rise: the 12
        // is still the odd one out when the others come later.
        std::vector<Reading> late = readings;
        late[2].ts = t + (40 * Minute);
        late[3].ts = t + (41 * Minute);
        late[4].ts = t + (42 * Minute);
        QCOMPARE(Calibration::credible(late, Week).size(), late.size() - 1);
    }

    // Filtering what was already filtered changes nothing, however the
    // readings are laid out: the report and the fit each filter, and must keep
    // the same ones. Here the first 12 is backed by the second until the three
    // 7s set the second aside.
    void filteringIsStable() {
        const std::int64_t reset = 1000 * Hour;
        const std::int64_t t = reset - Week + (10 * Hour);
        const std::vector<double> levels{12, 12, 7, 7, 7};
        std::vector<Reading> readings;
        readings.reserve(levels.size());
        std::int64_t at = t;
        for (const double level : levels) {
            Reading r = reading(at, "weekly", level, reset, "statusline");
            r.session = QString("s%1").arg(readings.size()).toStdString();
            readings.push_back(r);
            at += Minute;
        }
        const std::vector<Reading> once = Calibration::credible(readings, Week);
        const std::vector<Reading> twice = Calibration::credible(once, Week);
        QCOMPARE(twice.size(), once.size());
        QCOMPARE(once.size(), 3);
    }

    // Clearing the shares drops the provider's, starts a new generation so a
    // report that loaded before can't save back, and leaves other providers alone.
    void theStoreClearsSharesAndStartsANewGeneration() {
        const QTemporaryDir dir;
        SqliteStore store(dir.filePath("allot.db"));
        WindowShares held;
        held.start = 1'000'000;
        held.projects["/p/a"].percent = 12;
        QVERIFY(!store.saveShares("claude", "main", "weekly", held).failed);
        QVERIFY(!store.saveShares("other", "main", "weekly", held).failed);
        const WindowShares loaded = store.loadShares("claude", "main", "weekly");
        QVERIFY(store.clearShares("claude"));
        QVERIFY(store.loadShares("claude", "main", "weekly").projects.empty());
        QCOMPARE(store.loadShares("claude", "main", "weekly").generation, loaded.generation + 1);
        QCOMPARE(store.loadShares("other", "main", "weekly").projects.at("/p/a").percent, 12.0);
        static_cast<void>(store.saveShares("claude", "main", "weekly", loaded));
        QVERIFY(store.loadShares("claude", "main", "weekly").projects.empty());
    }

    // A project's key is the name the environment gives its folder, else its
    // repository's name, else its worktree workspace's, else its folder's.
    void aProjectIsKeyedByItsRepositoryName() {
        FakeWorkspaces workspaces;
        FakeProjectKeys store;
        workspaces.repositories.insert("/home/me/Work/app", "storefront");
        workspaces.workspaces.insert("/home/me/Work/tool");
        const ProjectKeys keys(workspaces, store);
        QCOMPARE(keys.keyFor("/home/me/Work/app"), std::string("storefront"));
        QCOMPARE(keys.keyFor("/home/me/Work/tool/master"), std::string("tool"));
        QCOMPARE(keys.keyFor("/home/me/Work/notes"), std::string("notes"));
        QCOMPARE(keys.keyFor("storefront"), std::string("storefront"));  // a key already
        QCOMPARE(keys.keyFor("/"), std::string("/"));

        const ProjectKeys named(workspaces, store, {"/workspace", "allot"});
        QCOMPARE(named.keyFor("/workspace"), std::string("allot"));
        QCOMPARE(named.keyFor("/workspace/src"), std::string("allot"));
        QCOMPARE(named.keyFor("/workspaces"), std::string("workspaces"));  // not inside it
        QCOMPARE(named.keyFor("/home/me/Work/app"), std::string("storefront"));
    }

    // A key, once given, stays: the folder can be gone, or point elsewhere, later.
    void aProjectKeepsTheKeyItWasGiven() {
        FakeWorkspaces workspaces;
        FakeProjectKeys store;
        workspaces.repositories.insert("/w/app", "storefront");
        ProjectKeys keys(workspaces, store);
        QCOMPARE(keys.of("/w/app"), std::string("storefront"));
        workspaces.repositories.remove("/w/app");
        QCOMPARE(keys.of("/w/app"), std::string("storefront"));
        QCOMPARE(workspaces.asked, 1);

        store.recorded = {"/w/app", "/w/old", "provisional-name"};
        QCOMPARE(keys.keyAll(), 1);  // only the path that had none; a name isn't a path
        QCOMPARE(store.keys.at("/w/old"), std::string("old"));
        QCOMPARE(keys.keyAll(), 0);
        QCOMPARE(store.added, 2);  // nothing left to key is no write
    }

    // A folder inside a keyed project is that project, in a batch as well as
    // one at a time and whatever order they come in, unless it is a repository
    // of its own; a key that rests on a failed git lookup isn't kept.
    void aFolderInsideAProjectInheritsItsKey() {
        FakeWorkspaces workspaces;
        FakeProjectKeys store;
        workspaces.repositories.insert("/w/app", "app");
        workspaces.repositories.insert("/w/app/vendor/lib", "lib");
        store.keys = {{"/w/app", "custom"}};
        ProjectKeys keys(workspaces, store);
        QCOMPARE(keys.of("/w/app/src"), std::string("custom"));
        QCOMPARE(keys.of("/w/app/vendor/lib"), std::string("lib"));
        QCOMPARE(keys.of("/w/apps"), std::string("apps"));  // beside it, not in it

        QCOMPARE(keys.keyPaths({"/w/notes/docs", "/w/notes"}), 2);
        QCOMPARE(store.keys.at("/w/notes"), std::string("notes"));
        QCOMPARE(store.keys.at("/w/notes/docs"), std::string("notes"));
        QCOMPARE(keys.keyPaths({"/w/app/docs"}), 1);
        QCOMPARE(store.keys.at("/w/app/docs"), std::string("custom"));

        workspaces.failing.insert("/w/flaky");
        QCOMPARE(keys.of("/w/flaky"), std::string("/w/flaky"));  // what its usage is counted under
        QCOMPARE(keys.keyFor("/w/flaky"), std::string("flaky"));
        QCOMPARE(store.keys.count("/w/flaky"), std::size_t{0});
        QCOMPARE(keys.keyPaths({"/w/flaky"}), 0);
        workspaces.failing.clear();
        workspaces.repositories.insert("/w/flaky", "real");
        QCOMPARE(keys.of("/w/flaky"), std::string("real"));
    }

    // A folder that projects are kept in (a session was once started in
    // ~/Work) doesn't give them its name; what it gave before is put right once.
    void aFolderOfProjectsDoesNotNameThem() {
        FakeWorkspaces workspaces;
        FakeProjectKeys store;
        workspaces.holders = {"/h/Work"};
        workspaces.workspaces = {"/h/Work/scope"};
        workspaces.repositories.insert("/h/Work/nexus", "nexus");
        ProjectKeys keys(workspaces, store);
        const std::vector<std::string> paths{"/h/Work",           "/h/Work/scope", "/h/Work/scope/master",
                                             "/h/Work/nexus/src", "/h/Work/notes", "/h/Work/gone"};
        const std::map<std::string, std::string> right{{"/h/Work", "Work"},
                                                       {"/h/Work/scope", "scope"},
                                                       {"/h/Work/scope/master", "scope"},
                                                       {"/h/Work/nexus/src", "nexus"},
                                                       {"/h/Work/notes", "notes"},
                                                       {"/h/Work/gone", "gone"}};
        QCOMPARE(keys.keyPaths(paths), 6);
        QVERIFY(store.keys == right);

        for (const std::string &path : paths)
            store.keys.insert_or_assign(path, "Work");
        store.keys.insert_or_assign("/h/Work/kept", "custom");
        workspaces.failing = {"/h/Work"};
        QVERIFY(!keys.repair());  // git can't say: left for the next time
        QVERIFY(!store.repaired);
        QCOMPARE(store.keys.at("/h/Work/scope"), std::string("Work"));
        workspaces.failing.clear();
        QVERIFY(keys.repair());
        QCOMPARE(store.keys.at("/h/Work/kept"), std::string("custom"));
        store.keys.erase("/h/Work/kept");
        QVERIFY(store.keys == right);

        // Once: a key set since stays.
        store.keys.insert_or_assign("/h/Work/notes", "Work");
        QVERIFY(keys.repair());
        QCOMPARE(store.keys.at("/h/Work/notes"), std::string("Work"));
        // Again when asked: an older version can still have been running.
        QVERIFY(keys.repair(true));
        QVERIFY(store.keys == right);

        // A name the environment gave them all isn't the folder's: it stays.
        for (const std::string &path : paths)
            store.keys.insert_or_assign(path, "team");
        const std::map<std::string, std::string> named = store.keys;
        QVERIFY(keys.repair(true));
        QVERIFY(store.keys == named);
    }

    // A key that can't be stored leaves the path, which usage is still counted
    // under; a key another process stored first is the one.
    void aProjectIsCountedUnderTheStoredKey() {
        FakeWorkspaces workspaces;
        FakeProjectKeys store;
        workspaces.repositories.insert("/w/app", "app");
        ProjectKeys keys(workspaces, store);
        store.failing = true;
        QCOMPARE(keys.of("/w/app"), std::string("/w/app"));
        store.failing = false;
        store.racing = {{"/w/app", "first"}};
        QCOMPARE(keys.of("/w/app"), std::string("first"));

        // What is inside a folder follows the key that was stored for it,
        // even when another process stored its own first.
        workspaces.repositories.insert("/w/lib", "lib");
        store.racing = {{"/w/lib", "custom"}};
        static_cast<void>(keys.keyPaths({"/w/lib/docs", "/w/lib"}));
        QCOMPARE(store.keys.at("/w/lib"), std::string("custom"));
        QCOMPARE(store.keys.at("/w/lib/docs"), std::string("custom"));
    }

    // Budgets, names, reserve marks and merges move from paths to keys; where
    // two paths land on one key the key's own entry, then the first path's, wins.
    void budgetsMoveFromPathsToKeys() {
        Budgets b;
        b.set("/w/app", Budget::of({{"weekly", 20}}));
        b.set("/w/app2", Budget::of({{"weekly", 30}}));
        b.set("solo", Budget::of({{"weekly", 5}}));
        b.set("/w/solo", Budget::of({{"weekly", 50}}));
        b.setName("/w/app2", "Store");
        b.setReserveUser("/w/app", true);
        b.setReserveUser("/w/app2", true);
        QVERIFY(!b.merge("/w/old", "/w/app"));    // both ends become one project
        QVERIFY(!b.merge("/w/tool", "/w/solo"));  // a merge that still joins two
        b.rekey({{"/w/app", "app"}, {"/w/app2", "app"}, {"/w/old", "app"}, {"/w/solo", "solo"}, {"/w/tool", "tool"}});
        QCOMPARE(b.get("app"), Budget::of({{"weekly", 20}}));
        QCOMPARE(b.get("solo"), Budget::of({{"weekly", 5}}));
        QVERIFY(!b.get("/w/app").isSet());
        QCOMPARE(b.name("app"), std::string("Store"));
        QCOMPARE(b.reserveUsers(), std::vector<std::string>{"app"});
        QCOMPARE(b.merges().size(), std::size_t(1));
        QCOMPARE(b.resolve("tool"), std::string("solo"));
        QCOMPARE(b.mentioned(), (std::vector<std::string>{"app", "solo", "tool"}));

        // A merge already from a key wins over one that lands on it.
        Budgets m;
        QVERIFY(!m.merge("/w/app", "tool"));
        QVERIFY(!m.merge("b", "c"));
        QVERIFY(!m.merge("app", "solo"));
        m.rekey({{"/w/app", "app"}});
        QCOMPARE(m.resolve("app"), std::string("solo"));
        // The merge kept keeps its own place in the order, made after b's.
        QCOMPARE(m.data().mergeOrder, (std::vector<std::string>{"b", "app"}));
    }

    // The budget service moves only what is still named by a path, and stores
    // nothing when nothing is.
    void theBudgetServiceRekeysOnlyPaths() {
        FakeBudgetStore store;
        BudgetService service(store);
        QVERIFY(service.setBudget("/w/app", Budget::of({{"weekly", 20}})).ok());
        QVERIFY(service.setBudget("kept", Budget::of({{"weekly", 10}})).ok());
        const auto keyOf = [](const std::string &path) { return path == "/w/app" ? "app" : "other"; };
        const BudgetEdit moved = service.rekey(keyOf);
        QVERIFY(moved.ok() && moved.changed);
        Budgets now;
        QVERIFY(service.load(now).ok());
        QCOMPARE(now.get("app"), Budget::of({{"weekly", 20}}));
        QCOMPARE(now.get("kept"), Budget::of({{"weekly", 10}}));
        QVERIFY(!service.rekey(keyOf).changed);
    }

    // An alert given under a path ("<account>:<path>") counts for its key, so
    // it isn't given again once the project is keyed.
    void anAlertMovesToTheProjectKey() {
        const QTemporaryDir dir;
        SqliteStore store(dir.filePath("allot.db"));
        QVERIFY(store.firstTime({"seat:/w/app", "weekly", 100, 1, "p"}));
        QVERIFY(store.firstTime({"/w/app", "weekly", 100, 1, "p"}));
        QVERIFY(store.firstTime({"seat:/x/w/app", "weekly", 100, 1, "p"}));
        QVERIFY(store.addProjectKeys({{"/w/app", "app"}}));
        QVERIFY(!store.firstTime({"seat:app", "weekly", 100, 1, "p"}));
        QVERIFY(!store.firstTime({"app", "weekly", 100, 1, "p"}));
        QVERIFY(!store.firstTime({"seat:/x/w/app", "weekly", 100, 1, "p"}));  // another path stays
    }

    // The store counts usage under each path's key, and forgets the shares
    // worked out under the paths when keys are added.
    void theStoreCountsUsageUnderProjectKeys() {
        const QTemporaryDir dir;
        SqliteStore store(dir.filePath("allot.db"));
        QVERIFY(store.ok());
        ScanBatch batch;
        batch.provider = "claude";
        batch.path = "/t/s1.jsonl";
        for (const char *project : {"/w/app", "/w/app-feature", "/w/notes"}) {
            Message m;
            m.id = std::string("m") + project;
            m.ts = 1000;
            m.project = project;
            m.tokens.output = 10;
            batch.messages.push_back(m);
        }
        QCOMPARE(store.commit(batch), 3);
        WindowShares held;
        held.start = 1'000'000;
        held.projects["/w/app"].percent = 12;
        QVERIFY(!store.saveShares("claude", "main", "weekly", held).failed);
        QCOMPARE(store.unkeyedProjects().size(), std::size_t(3));

        QVERIFY(store.addProjectKeys({{"/w/app", "app"}, {"/w/app-feature", "app"}}));
        QCOMPARE(store.unkeyedProjects(), std::vector<std::string>{"/w/notes"});
        QVERIFY(store.loadShares("claude", "main", "weekly").projects.empty());
        const std::vector<ProjectTotal> totals = store.projectTotals("claude");
        QCOMPARE(totals.size(), std::size_t(2));
        QCOMPARE(totals.front().project, std::string("/w/notes"));
        QCOMPARE(totals.back().project, std::string("app"));
        QCOMPARE(totals.back().tokens.output, std::int64_t(20));
        QCOMPARE(store.messages("claude", 0).front().project, std::string("app"));
        // A path keeps its first key.
        QVERIFY(store.addProjectKeys({{"/w/app", "else"}}));
        QCOMPARE(store.projectKeys().at("/w/app"), std::string("app"));
    }

    // The origin's URL names the repository, whatever its form.
    void aRemoteUrlNamesItsRepository() {
        QCOMPARE(GitWorkspace::nameInUrl("git@github.com:me/allot.git\n"), QString("allot"));
        QCOMPARE(GitWorkspace::nameInUrl("https://git.example.net/me/allot/"), QString("allot"));
        QCOMPARE(GitWorkspace::nameInUrl("ssh://host:2222/srv/allot.git"), QString("allot"));
        QCOMPARE(GitWorkspace::nameInUrl("allot"), QString("allot"));
        QCOMPARE(GitWorkspace::nameInUrl(""), QString(""));
    }

    // A refit that moves a calibrated rate by a factor of two or more says the
    // earlier fit was wrong; a drift, or a fit that wasn't calibrated, doesn't.
    void aMaterialChangeOfTheRateIsTold() {
        const auto fitOf = [](double opus, bool calibrated) {
            Fit f;
            f.calibrated = calibrated;
            f.perUnit = {{"opus", opus}, {"sonnet", opus * 0.6}};
            return f;
        };
        QVERIFY(Calibration::movedMaterially(fitOf(1e-8, true), fitOf(2e-7, true)));
        QVERIFY(Calibration::movedMaterially(fitOf(2e-7, true), fitOf(1e-7, true)));
        QVERIFY(!Calibration::movedMaterially(fitOf(2e-7, true), fitOf(2.6e-7, true)));
        QVERIFY(!Calibration::movedMaterially(fitOf(2e-7, true), fitOf(1.2e-7, true)));
        QVERIFY(!Calibration::movedMaterially(fitOf(1e-8, false), fitOf(2e-7, true)));
        QVERIFY(!Calibration::movedMaterially(fitOf(1e-8, true), fitOf(2e-7, false)));
        QVERIFY(!Calibration::movedMaterially(Fit(), fitOf(2e-7, true)));
    }

    // Shares held from a fit that turns out to be wrong would stay for the
    // week (a share never falls). When the refit moves the rate materially the
    // retained shares are cleared, and the report rebuilds them from the new fit.
    void aMaterialRefitClearsTheRetainedShares() {
        PlanWeek w;
        FakeClock clock(w.start + (3 * Hour));
        const ReportService reports(w.provider, w.store, w.cache, w.names, clock);
        const Budgets budgets;
        for (int k = 1; k <= 8; ++k)
            w.step(k, "/p/a", 3, 2);
        clock.set(w.start + (18 * Hour));
        static_cast<void>(reports.build(budgets));
        QCOMPARE(w.cache.clears, 0);
        // Plant a fit from a week of bad readings: a tenth of the true rate.
        CachedFit bad = w.cache.load("fake", "main", "fake.week");
        QVERIFY(bad.fit.calibrated);
        for (auto &entry : bad.fit.perUnit)
            entry.second /= 10;
        bad.at = clock.now() - Hour;
        w.cache.save("fake", "main", "fake.week", bad);
        clock.set(clock.now() + (10 * Minute));
        static_cast<void>(reports.build(budgets));
        QCOMPARE(w.cache.clears, 1);
        // The next refit agrees with the one just made: nothing more is cleared.
        clock.set(clock.now() + (10 * Minute));
        static_cast<void>(reports.build(budgets));
        QCOMPARE(w.cache.clears, 1);
    }

    // The fit on a week whose readings include both of those must find the
    // rate of the week, not a rate dragged down by one step that spans a
    // week of other usage.
    void fitIgnoresForeignAndContradictedReadings() {
        std::vector<Sample> samples;
        std::vector<Reading> readings;
        samples.reserve(21);
        readings.reserve(26);
        double percent = 0;
        const std::int64_t reset = 200 * Hour;
        std::int64_t t = reset - Week;
        readings.push_back(reading(t - (3LL * 24 * Hour), "weekly", 17, reset, "statusline"));
        samples.push_back({t - (3LL * 24 * Hour) - Hour, "opus", 9e8});  // last week's usage
        for (int step = 0; step < 20; ++step) {
            const double opus = 300000 + (50000.0 * (step % 4));
            samples.push_back({t + (Hour / 4), "opus", opus});
            percent += 2e-6 * opus;
            t += Hour;
            readings.push_back(reading(t, "weekly", percent, reset, "statusline"));
            if (step == 9) {
                Reading spike = reading(t + Minute, "weekly", percent + 6, reset, "statusline");
                spike.session = "spike";
                readings.push_back(spike);
                for (int other = 0; other < 3; ++other) {
                    Reading r = reading(t + ((2 + other) * Minute), "weekly", percent, reset, "statusline");
                    r.session = QString("other%1").arg(other).toStdString();
                    readings.push_back(r);
                }
            }
        }
        const Fit fit = Calibration::fit(claudeWindow("weekly"), Claude.prices, readings, samples, 0.5);
        QVERIFY(fit.calibrated);
        QCOMPARE(fit.outliers, 0);
        QVERIFY2(qAbs(fit.perUnit.at("opus") - 2e-6) < 2e-8, qPrintable(QString::number(fit.perUnit.at("opus"))));
    }

    // Readings backdated by a status line that woke after a quiet spell are
    // false big steps: the fit must not read them as someone else's usage.
    void aBackdatedSpikeDoesNotMakeTheFitSeeElsewhere() {
        const FakeProvider provider;
        const WindowSpec &week = provider.info().windows.front();
        const std::int64_t reset = 200 * Hour;
        const std::int64_t start = reset - Week;
        std::vector<Sample> samples;
        std::vector<Reading> readings;
        // Two points an hour for 40 hours, read every twenty minutes by the plan's record.
        readings.reserve(121);
        samples.reserve(40);
        for (std::int64_t third = 0; third < 120; ++third) {
            Reading r = reading(start + (third * 20 * Minute), "fake.week",
                                2.0 * std::floor(static_cast<double>(third) / 3), reset, "omarchy");
            r.account = "main";
            readings.push_back(r);
        }
        for (std::int64_t hour = 0; hour < 40; ++hour)
            samples.push_back({start + (hour * Hour) + (Hour / 2), "any", 1e6});
        const Fit clean = Calibration::fit(week, provider.info().prices, readings, samples, 0.5);
        QVERIFY(clean.calibrated);
        QCOMPARE(clean.outliers, 0);
        // A session wakes at hour 60's level, dated 30 hours back.
        Reading spike = reading(start + (5 * Hour) + Minute, "fake.week", 60, reset, "statusline");
        spike.session = "x";
        spike.account = "main";
        readings.push_back(spike);
        const Fit fit = Calibration::fit(week, provider.info().prices, readings, samples, 0.5);
        QVERIFY(fit.calibrated);
        QCOMPARE(fit.outliers, 0);
        QVERIFY2(fit.rmse < 0.05, qPrintable(QString::number(fit.rmse)));
        QVERIFY2(qAbs(fit.perUnit.at("any") - clean.perUnit.at("any")) < 1e-9,
                 qPrintable(QString::number(fit.perUnit.at("any"))));
    }

    // A reading lags the usage it reports by minutes, so a busy step can carry
    // some of its neighbour's points. The week still adds up, and so must the
    // rate: it is the points that rose over the cost that was spent, not what
    // the busiest steps alone say.
    void fitIsNotSetByTheBusiestSteps() {
        std::vector<Sample> samples;
        std::vector<Reading> readings;
        samples.reserve(12);
        readings.reserve(12);
        const std::int64_t reset = 200 * Hour;
        std::int64_t t = reset - Week;
        double percent = 0;
        // Ten quiet steps of 2 points, then two busy ones, the first read 2
        // points short of its 10 and the second those 2 over its 5. Opus is
        // worth 2e-6 points per unit.
        const std::vector<std::pair<double, double>> steps{{1e6, 2}, {1e6, 2}, {1e6, 2}, {1e6, 2},
                                                           {1e6, 2}, {1e6, 2}, {1e6, 2}, {1e6, 2},
                                                           {1e6, 2}, {1e6, 2}, {5e6, 8}, {2.5e6, 7}};
        for (const auto &[units, points] : steps) {
            samples.push_back({t + (Hour / 2), "opus", units});
            percent += points;
            t += Hour;
            readings.push_back(reading(t, "weekly", percent, reset, "statusline"));
        }
        const Fit fit = Calibration::fit(claudeWindow("weekly"), Claude.prices, readings, samples, 0.5);
        QVERIFY(fit.calibrated);
        QCOMPARE(fit.outliers, 0);
        QVERIFY2(qAbs(fit.perUnit.at("opus") - 2e-6) < 1e-9, qPrintable(QString::number(fit.perUnit.at("opus"))));
    }

    // The window length is a provider's declaration, a program constant: every
    // window of the providers allot has is longer than zero.
    void declaredWindowsHaveALength() {
        const ProviderInfo claude = ClaudeProvider::describe();
        for (const WindowSpec &w : claude.windows)
            QVERIFY(w.length > 0);
        const FakeProvider fake;
        for (const WindowSpec &w : fake.info().windows)
            QVERIFY(w.length > 0);
    }

    // A reading with numbers that can't be real is refused where it enters.
    void readingServiceRefusesImpossibleReadings() {
        const QTemporaryDir dir;
        SqliteStore store(dir.filePath("allot.db"));
        ReadingService service(store, "claude");
        const std::int64_t reset = 1000 * Hour;
        const double nan = std::numeric_limits<double>::quiet_NaN();
        QCOMPARE(
            service.record({reading(10 * Hour, "weekly", nan, reset, "omarchy"),
                            reading(-1, "weekly", 5, reset, "omarchy"), reading(10 * Hour, "weekly", 5, -1, "omarchy"),
                            reading(10 * Hour, "weekly", 5, std::numeric_limits<std::int64_t>::max(), "omarchy"),
                            reading(10 * Hour, "weekly", 5, reset, "omarchy")}),
            1);
    }

    // A reset time from a plan record that is not a time (too big, or not a
    // number) reads as unknown, not as an out-of-range conversion.
    void resetTimesOutOfRangeAreUnknown() {
        QCOMPARE(Times::parse(QJsonValue(1e300)), std::int64_t(0));
        QCOMPARE(Times::parse(QJsonValue(-1e300)), std::int64_t(0));
        QCOMPARE(Times::parse(QJsonValue(QStringLiteral("1e300"))), std::int64_t(0));
        QCOMPARE(Times::parse(QJsonValue(1700000000)), std::int64_t(1700000000000));
        // The int64 edge: the last milliseconds that fit, and the first that don't.
        QCOMPARE(Times::parse(QJsonValue(9.0e18)), std::int64_t(9000000000000000000LL));
        QCOMPARE(Times::parse(QJsonValue(9.3e18)), std::int64_t(0));
        QCOMPARE(Times::parse(QJsonValue(-9.3e18)), std::int64_t(0));
        QCOMPARE(Times::parse(QJsonValue(std::numeric_limits<double>::max())), std::int64_t(0));
    }

    void readsLimitMessages() {
        const std::int64_t at = QDateTime::fromString("2026-11-26T13:42:33Z", Qt::ISODate).toMSecsSinceEpoch();
        const auto r = Readings::fromLimitMessage(
            "You've hit your weekly limit · resets Dec 1, 10pm (America/Edmonton)", at, "s1");
        QCOMPARE(r.size(), 2);
        QCOMPARE(r[1].percent, 100.0);
        QCOMPARE(r[1].session, QString("s1"));
        // The time zone database has Edmonton at UTC-6 in December 2026, so
        // 10pm there is 04:00 UTC, which is what Anthropic's endpoint reports.
        QCOMPARE(QDateTime::fromMSecsSinceEpoch(r[1].resetsAt).toUTC(),
                 QDateTime::fromString("2026-12-02T04:00:00Z", Qt::ISODate));
        QCOMPARE(r[0].ts, r[1].resetsAt - (7LL * 24 * Hour));
        QCOMPARE(r[0].percent, 0.0);

        const auto session = Readings::fromLimitMessage(
            "You've hit your 5-hour limit · resets 6:50pm (America/Edmonton)",
            QDateTime::fromString("2026-11-24T23:23:45Z", Qt::ISODate).toMSecsSinceEpoch(), "s");
        QCOMPARE(session.size(), 2);
        QCOMPARE(session[1].window, QString("session"));
        QCOMPARE(QDateTime::fromMSecsSinceEpoch(session[1].resetsAt).toUTC(),
                 QDateTime::fromString("2026-11-25T00:50:00Z", Qt::ISODate));
        QCOMPARE(Readings::fromLimitMessage("You've hit your Fable limit · resets Nov 26, 7am (America/Edmonton)",
                                            at - (6LL * 24 * Hour), "s")
                     .at(1)
                     .window,
                 QString("fable"));
        QVERIFY(Readings::fromLimitMessage("You've hit your monthly spend limit · raise it", at, "s").empty());
    }

    // Two accounts over the same transcripts: a hit message names its
    // account by its reset schedule, and an exhausted account can't answer.
    void attributesResponsesToAccounts() {
        const QTemporaryDir dir;
        qputenv("ALLOT_ACCOUNTS", dir.filePath("accounts.json").toUtf8());
        qputenv("ALLOT_OMARCHY_USAGE", dir.filePath("usage.json").toUtf8());
        const QString workHome = dir.filePath("work");
        QDir().mkpath(workHome + "/session-env/s1");
        write(
            dir.filePath("accounts.json"),
            QJsonDocument(
                QJsonObject{{"active", "main"},
                            {"accounts",
                             QJsonArray{QJsonObject{{"id", "main"}, {"label", "Main"}, {"home", ""}, {"primary", true}},
                                        QJsonObject{{"id", "work"}, {"label", "Work"}, {"home", workHome}}}}})
                .toJson());
        // Dates ahead of the real clock: a session's account is known from when
        // its folder was created, which is now, so a fixed past date would
        // come before the session existed.
        const QDateTime resetsAt =
            QDateTime::fromSecsSinceEpoch(((QDateTime::currentSecsSinceEpoch() / 3600) + 96) * 3600, QTimeZone::UTC);
        const std::int64_t workReset = resetsAt.toMSecsSinceEpoch();
        const QString resetText =
            QLocale::c().toString(resetsAt.toTimeZone(QTimeZone("America/Edmonton")), "MMM d, hap");
        write(
            dir.filePath("usage.json"),
            QJsonDocument(
                QJsonObject{{"accounts",
                             QJsonArray{QJsonObject{
                                 {"id", "work"},
                                 {"stale", true},
                                 {"fetchedAt", 1},
                                 {"limits", QJsonArray{QJsonObject{{"label", "Weekly (7-day)"},
                                                                   {"percent", 1.0},
                                                                   {"resetsAt", resetsAt.toString(Qt::ISODate)}}}}}}}})
                .toJson());
        SqliteStore store(dir.filePath("allot.db"));
        const std::int64_t hit = workReset - (3LL * 24 * Hour);
        ReadingService(store, "claude")
            .record(Readings::fromLimitMessage(
                toStd("You've hit your weekly limit · resets " + resetText + " (America/Edmonton)"), hit, "s1"));

        const ClaudeProvider claude;
        const Attribution attribution(claude.info(), store, claude.plan(), claude.accounts());
        QCOMPARE(attribution.owner(workReset), QString("work"));
        QCOMPARE(attribution.account("s1", hit - Hour), QString("work"));  // Its session-env says so.
        QCOMPARE(attribution.account("s1", hit + Hour), QString("main"));  // Work is out until its reset.
        QCOMPARE(attribution.account("other", hit - Hour), QString("main"));
        qunsetenv("ALLOT_ACCOUNTS");
        qunsetenv("ALLOT_OMARCHY_USAGE");
    }

    // Omarchy's switcher seats one account's login in the home every session
    // starts in; the registry says which, and the others wait elsewhere.
    void seatedAccountOwnsTheSharedHome() {
        const QTemporaryDir dir;
        EnvGuard env;
        env.set("ALLOT_ACCOUNTS", dir.filePath("accounts/claude.json"));
        env.set("ALLOT_CLAUDE_DIR", dir.filePath("shared"));
        const QString workHome = dir.filePath("work");
        const auto registry = [&](const QJsonObject &extra) {
            QJsonObject o{
                {"active", "work"},
                {"accounts", QJsonArray{QJsonObject{{"id", "main"}, {"label", "Main"}, {"home", ""}, {"primary", true}},
                                        QJsonObject{{"id", "work"}, {"label", "Work"}, {"home", workHome}}}}};
            for (auto it = extra.begin(); it != extra.end(); ++it)
                o.insert(it.key(), it.value());
            write(dir.filePath("accounts/claude.json"), QJsonDocument(o).toJson());
        };
        const ClaudeAccounts claude;
        registry({{"seated", "work"}});
        Accounts known = claude.accounts();
        QVERIFY(known.seating());
        QCOMPARE(known.seated(), std::string("work"));
        QCOMPARE(known.get("work").home, toStd(dir.filePath("shared")));
        QCOMPARE(known.get("main").home, toStd(dir.filePath("accounts/claude/.primary")));
        // The primary seated: it is home, and the other has its own.
        registry({{"seated", "main"}});
        known = claude.accounts();
        QCOMPARE(known.seated(), std::string("main"));
        QCOMPARE(known.get("main").home, toStd(dir.filePath("shared")));
        QCOMPARE(known.get("work").home, toStd(workHome));
        // A key naming no account seats the primary, as Omarchy reads it.
        registry({{"seated", "gone"}});
        QCOMPARE(claude.accounts().seated(), std::string("main"));
        // An older registry has no key: the shared home is the primary's.
        registry({});
        known = claude.accounts();
        QVERIFY(!known.seating());
        QCOMPARE(known.seated(), std::string("main"));
        QCOMPARE(known.get("main").home, toStd(dir.filePath("shared")));
        QCOMPARE(known.get("work").home, toStd(workHome));
    }

    // A session with no pin, or one pinned to the shared home (an empty
    // OMARCHY_AGENT_CLAUDE_HOME), runs as whoever is seated.
    void anEmptyPinIsTheSeatedAccount() {
        const QTemporaryDir dir;
        EnvGuard env;
        env.set("ALLOT_ACCOUNTS", dir.filePath("accounts/claude.json"));
        env.set("ALLOT_CLAUDE_DIR", dir.filePath("shared"));
        qunsetenv("CLAUDE_CONFIG_DIR");
        qunsetenv("OMARCHY_AGENT_CLAUDE_HOME");
        const QString workHome = dir.filePath("work");
        write(
            dir.filePath("accounts/claude.json"),
            QJsonDocument(
                QJsonObject{{"active", "work"},
                            {"seated", "work"},
                            {"accounts",
                             QJsonArray{QJsonObject{{"id", "main"}, {"label", "Main"}, {"home", ""}, {"primary", true}},
                                        QJsonObject{{"id", "work"}, {"label", "Work"}, {"home", workHome}}}}})
                .toJson());
        const ClaudeAccounts claude;
        QCOMPARE(claude.currentAccount(), std::string("work"));
        qputenv("OMARCHY_AGENT_CLAUDE_HOME", "");
        QCOMPARE(claude.currentAccount(), std::string("work"));
        // A session pinned to the parked primary's home is the primary.
        env.set("OMARCHY_AGENT_CLAUDE_HOME", dir.filePath("accounts/claude/.primary"));
        QCOMPARE(claude.currentAccount(), std::string("main"));
        qunsetenv("OMARCHY_AGENT_CLAUDE_HOME");
        env.set("CLAUDE_CONFIG_DIR", dir.filePath("shared"));
        QCOMPARE(claude.currentAccount(), std::string("work"));
    }

    // Folders in the seated home are flagged, since they belong to whoever
    // was seated; others are the account whose home holds them. The primary's
    // parked home dates from when its login first moved out.
    void flagsSessionFoldersOfTheSeatedHomeAndDatesThePark() {
        const QTemporaryDir dir;
        EnvGuard env;
        env.set("ALLOT_ACCOUNTS", dir.filePath("accounts/claude.json"));
        env.set("ALLOT_CLAUDE_DIR", dir.filePath("shared"));
        const QString workHome = dir.filePath("work");
        write(
            dir.filePath("accounts/claude.json"),
            QJsonDocument(
                QJsonObject{{"seated", "work"},
                            {"accounts",
                             QJsonArray{QJsonObject{{"id", "main"}, {"label", "Main"}, {"home", ""}, {"primary", true}},
                                        QJsonObject{{"id", "work"}, {"label", "Work"}, {"home", workHome}}}}})
                .toJson());
        QDir().mkpath(dir.filePath("shared/session-env/s1"));
        QDir().mkpath(dir.filePath("accounts/claude/.primary/session-env/s2"));
        const ClaudeAccounts claude;
        QVERIFY(claude.primaryParkedAt() > 0);
        const auto spans = claude.sessionSpans();
        QCOMPARE(spans.at("s1").size(), std::size_t(1));
        QCOMPARE(spans.at("s1").front().account, std::string("work"));
        QVERIFY(spans.at("s1").front().seatedHome);
        QCOMPARE(spans.at("s2").front().account, std::string("main"));
        QVERIFY(!spans.at("s2").front().seatedHome);
        QDir(dir.filePath("accounts/claude")).removeRecursively();
        QCOMPARE(claude.primaryParkedAt(), std::int64_t(0));
    }

    // The seated account's own home from the registry still holds its older
    // sessions: they stay its own, unflagged, and no folder is read twice.
    void anOlderHomeOfTheSeatedAccountKeepsItsSessions() {
        const QTemporaryDir dir;
        EnvGuard env;
        env.set("ALLOT_ACCOUNTS", dir.filePath("accounts/claude.json"));
        env.set("ALLOT_CLAUDE_DIR", dir.filePath("shared"));
        const QString workHome = dir.filePath("accounts/claude/work");
        write(
            dir.filePath("accounts/claude.json"),
            QJsonDocument(
                QJsonObject{{"seated", "work"},
                            {"accounts",
                             QJsonArray{QJsonObject{{"id", "main"}, {"label", "Main"}, {"home", ""}, {"primary", true}},
                                        QJsonObject{{"id", "work"}, {"label", "Work"}, {"home", workHome}}}}})
                .toJson());
        QDir().mkpath(workHome + "/session-env/old");
        QDir().mkpath(dir.filePath("shared/session-env/new"));
        const auto spans = ClaudeAccounts().sessionSpans();
        QCOMPARE(spans.at("old").size(), std::size_t(1));
        QCOMPARE(spans.at("old").front().account, std::string("work"));
        QVERIFY(!spans.at("old").front().seatedHome);
        QCOMPARE(spans.at("new").size(), std::size_t(1));
        QVERIFY(spans.at("new").front().seatedHome);
        // Attributed, the old session stays with Work whoever sat at the time.
        FakeProvider provider;
        FakeUsageStore store;
        provider.account.known = Accounts{
            {{"main", "Main", "/h/main", "Max", true}, {"work", "Work", "/h/w", "Pro", false}}, "work", "work"};
        provider.account.spans["old"] = {{100, "work", false}};
        store.seats = {{0, "main", "fake"}, {1000, "work", "fake"}};
        const Attribution attribution(provider.declared, store, provider.plan(), provider.accounts());
        QCOMPARE(attribution.account("old", 500), std::string("work"));
    }

    // Recording a seat can move earlier responses to another account, so the
    // shares kept from before are dropped; seeing the same seat drops nothing.
    void recordingASeatDropsTheShares() {
        FakeProvider provider;
        FakeUsageStore store;
        FakeFitCache cache;
        const FakeClock clock(5000);
        provider.account.known = Accounts{
            {{"main", "Main", "/h/main", "Max", true}, {"work", "Work", "/h/w", "Pro", false}}, "work", "work"};
        SeatService(provider, store, cache, clock).observe();
        QCOMPARE(cache.clears, 1);
        SeatService(provider, store, cache, clock).observe();
        QCOMPARE(cache.clears, 1);
    }

    // A store that can't write the seat leaves the caller going: nothing is
    // asserted, and the next call tries again.
    void aSeatThatCannotBeWrittenIsSkipped() {
        class RefusingStore : public FakeUsageStore {
          public:
            bool observeSeat(const std::string & /*provider*/, const SeatObserver & /*observer*/) override {
                return false;
            }
        };
        FakeProvider provider;
        RefusingStore store;
        FakeFitCache cache;
        const FakeClock clock(5000);
        provider.account.known = Accounts{
            {{"main", "Main", "/h/main", "Max", true}, {"work", "Work", "/h/w", "Pro", false}}, "work", "work"};
        SeatService(provider, store, cache, clock).observe();
        QVERIFY(store.seatChanges("fake").empty());
        QCOMPARE(cache.clears, 0);
    }

    // The observer runs with the history locked against every other writer,
    // so an observation can't be written after a newer one: a second
    // connection that tries meanwhile gets nothing in, and its observer (and
    // so its registry reading) never runs.
    void anObserverCannotWriteWhileAnotherHoldsTheSeatHistory() {
        const QTemporaryDir dir;
        SqliteStore first(dir.filePath("seats.db"));
        SqliteStore second(dir.filePath("seats.db"));
        QVERIFY(first.ok() && second.ok());
        bool secondRan = false;
        bool secondWrote = true;
        QVERIFY(first.observeSeat("claude", [&](const std::vector<SeatChange> &) {
            secondWrote = second.observeSeat("claude", [&](const std::vector<SeatChange> &) {
                secondRan = true;
                return std::vector<SeatChange>{{1, "main", "claude"}};
            });
            return std::vector<SeatChange>{{2, "work", "claude"}};
        }));
        QVERIFY(!secondWrote);
        QVERIFY(!secondRan);
        const auto seats = first.seatChanges("claude");
        QCOMPARE(seats.size(), std::size_t(1));
        QCOMPARE(seats[0].account, std::string("work"));
        // With the lock free, the next observer sees what was written.
        std::size_t seen = 0;
        QVERIFY(!second.observeSeat("claude", [&](const std::vector<SeatChange> &history) {
            seen = history.size();
            return std::vector<SeatChange>{};
        }));
        QCOMPARE(seen, std::size_t(1));
    }

    // A session that began in the shared home and later ran in another
    // (resumed under a pinned account) is that account's from then on.
    void aSessionResumedInAPinnedHomeBelongsToThatAccount() {
        FakeProvider provider;
        FakeUsageStore store;
        provider.account.known = Accounts{
            {{"main", "Main", "/h/main", "Max", true}, {"work", "Work", "/h/w", "Pro", false}}, "main", "main"};
        provider.account.spans["s"] = {{100, "main", true}, {1000, "work", false}};
        store.seats = {{0, "main", "fake"}};
        const Attribution attribution(provider.declared, store, provider.plan(), provider.accounts());
        QCOMPARE(attribution.account("s", 500), std::string("main"));
        QCOMPARE(attribution.account("s", 1500), std::string("work"));
    }

    // The login in the shared home keeps its profile in ~/.claude.json, and a
    // process pinned to another account's home does not read that account's
    // plan for it.
    void theSeatedAccountsPlanIgnoresAPinnedHome() {
        const QTemporaryDir dir;
        EnvGuard env;
        env.set("HOME", dir.filePath("home"));
        qunsetenv("ALLOT_CLAUDE_DIR");
        env.set("ALLOT_ACCOUNTS", dir.filePath("accounts/claude.json"));
        const QString parked = dir.filePath("accounts/claude/.primary");
        env.set("CLAUDE_CONFIG_DIR", parked);
        write(dir.filePath("home/.claude.json"), R"({"oauthAccount":{"planDisplayName":"Pro"}})");
        write(parked + "/.claude.json", R"({"oauthAccount":{"planDisplayName":"Ultra"}})");
        write(
            dir.filePath("accounts/claude.json"),
            QJsonDocument(
                QJsonObject{{"seated", "work"},
                            {"accounts",
                             QJsonArray{QJsonObject{{"id", "main"}, {"label", "Main"}, {"home", ""}, {"primary", true}},
                                        QJsonObject{{"id", "work"}, {"label", "Work"}, {"home", dir.filePath("w")}}}}})
                .toJson());
        const Accounts known = ClaudeAccounts().accounts();
        QCOMPARE(known.get("work").plan, std::string("Pro"));
        QCOMPARE(known.get("main").plan, std::string("Ultra"));
    }

    // A legacy profile inside the shared home still names the plan when there
    // is no state file, rather than the registry's older label.
    void aLegacyProfileInTheSharedHomeKeepsItsPlan() {
        const QTemporaryDir dir;
        EnvGuard env;
        env.set("HOME", dir.filePath("home"));
        qunsetenv("ALLOT_CLAUDE_DIR");
        qunsetenv("CLAUDE_CONFIG_DIR");
        env.set("ALLOT_ACCOUNTS", dir.filePath("accounts/claude.json"));
        write(dir.filePath("home/.claude/.config.json"), R"({"oauthAccount":{"planDisplayName":"Pro"}})");
        write(dir.filePath("accounts/claude.json"),
              QJsonDocument(
                  QJsonObject{
                      {"accounts",
                       QJsonArray{QJsonObject{
                           {"id", "main"}, {"label", "Main"}, {"home", ""}, {"plan", "Max"}, {"primary", true}}}}})
                  .toJson());
        QCOMPARE(ClaudeAccounts().accounts().get("main").plan, std::string("Pro"));
    }

    // The MCP registration lives in each login's own state file: the shared
    // home's is ~/.claude.json, and the parked primary's is inside its home.
    void mcpIsLookedForInTheStateFileOfEachLogin() {
        const QTemporaryDir dir;
        EnvGuard env;
        env.set("HOME", dir.filePath("home"));
        qunsetenv("ALLOT_CLAUDE_DIR");
        qunsetenv("CLAUDE_CONFIG_DIR");
        env.set("ALLOT_ACCOUNTS", dir.filePath("accounts/claude.json"));
        const QString parked = dir.filePath("accounts/claude/.primary");
        const QByteArray registered = R"({"mcpServers":{"allot":{}}})";
        write(
            dir.filePath("accounts/claude.json"),
            QJsonDocument(
                QJsonObject{{"seated", "work"},
                            {"accounts",
                             QJsonArray{QJsonObject{{"id", "main"}, {"label", "Main"}, {"home", ""}, {"primary", true}},
                                        QJsonObject{{"id", "work"}, {"label", "Work"}, {"home", dir.filePath("w")}}}}})
                .toJson());
        write(dir.filePath("home/.claude.json"), registered);
        const auto mcp = [] { return ClaudeSetup().status().part("mcp")->done; };
        QVERIFY(!mcp());  // the parked primary has none yet
        write(parked + "/.claude.json", registered);
        QVERIFY(mcp());
    }

    // With no history, the primary sat in the shared home from the start
    // until its login was first moved out, then the account seated now.
    void seatHistoryStartsFromWhenThePrimaryWasParked() {
        FakeProvider provider;
        FakeUsageStore store;
        const FakeClock clock(5000);
        FakeFitCache cache;
        provider.account.known = Accounts{
            {{"main", "Main", "/h/main", "Max", true}, {"work", "Work", "/h/w", "Pro", false}}, "work", "work"};
        provider.account.parkedAt = 1000;
        SeatService(provider, store, cache, clock).observe();
        const auto seats = store.seatChanges("fake");
        QCOMPARE(seats.size(), std::size_t(2));
        QCOMPARE(seats[0].account, std::string("main"));
        QCOMPARE(seats[0].since, std::int64_t(0));
        QCOMPARE(seats[1].account, std::string("work"));
        QCOMPARE(seats[1].since, std::int64_t(1000));
        // Seeing the same seat again records nothing; a switch records now.
        SeatService(provider, store, cache, clock).observe();
        QCOMPARE(store.seatChanges("fake").size(), std::size_t(2));
        provider.account.known = Accounts{
            {{"main", "Main", "/h/main", "Max", true}, {"work", "Work", "/h/w", "Pro", false}}, "main", "main"};
        SeatService(provider, store, cache, clock).observe();
        const auto after = store.seatChanges("fake");
        QCOMPARE(after.size(), std::size_t(3));
        QCOMPARE(after[2].account, std::string("main"));
        QCOMPARE(after[2].since, std::int64_t(5000));
    }

    // Without a parked primary there is nothing to date the first switch
    // by: the primary was always seated, and a different seat is now's.
    void seatHistoryWithoutAParkedPrimaryAssumesItAlwaysSat() {
        FakeProvider provider;
        FakeUsageStore store;
        const FakeClock clock(5000);
        FakeFitCache cache;
        provider.account.known = Accounts{
            {{"main", "Main", "/h/main", "Max", true}, {"work", "Work", "/h/w", "Pro", false}}, "work", "work"};
        SeatService(provider, store, cache, clock).observe();
        const auto seats = store.seatChanges("fake");
        QCOMPARE(seats.size(), std::size_t(2));
        QCOMPARE(seats[0].account, std::string("main"));
        QCOMPARE(seats[0].since, std::int64_t(0));
        QCOMPARE(seats[1].account, std::string("work"));
        QCOMPARE(seats[1].since, std::int64_t(5000));
        // The primary seated all along is one row.
        FakeUsageStore plain;
        provider.account.known = Accounts{{{"main", "Main", "/h/main", "Max", true}}, "main", "main"};
        SeatService(provider, plain, cache, clock).observe();
        QCOMPARE(plain.seatChanges("fake").size(), std::size_t(1));
    }

    // A switcher that doesn't seat leaves no history to keep.
    void seatHistoryIsLeftEmptyWithoutSeating() {
        const FakeProvider provider;
        FakeUsageStore store;
        const FakeClock clock(5000);
        FakeFitCache cache;
        SeatService(provider, store, cache, clock).observe();
        QVERIFY(store.seatChanges("fake").empty());
    }

    // A response from a session in the seated home belongs to the account
    // seated when it was made, whatever the session's recorded rows say; a
    // session in another home is still its own account's.
    void seatedHomeSessionsFollowTheSeatAcrossASwitch() {
        FakeProvider provider;
        FakeUsageStore store;
        provider.account.known = Accounts{
            {{"main", "Main", "/h/main", "Max", true}, {"work", "Work", "/h/w", "Pro", false}}, "work", "work"};
        provider.account.spans["shared"] = {{100, "work", true}};
        provider.account.spans["legacy"] = {{100, "work", false}};
        // Rows recorded under seating all said the account seated at the time of writing.
        store.sessions = {{"shared", "work", 3000, "fake"}, {"legacy", "main", 3000, "fake"}};
        store.seats = {{0, "main", "fake"}, {1000, "work", "fake"}, {2000, "main", "fake"}, {3000, "work", "fake"}};
        const Attribution attribution(provider.declared, store, provider.plan(), provider.accounts());
        QCOMPARE(attribution.account("shared", 500), std::string("main"));
        QCOMPARE(attribution.account("shared", 1500), std::string("work"));
        QCOMPARE(attribution.account("shared", 2500), std::string("main"));
        QCOMPARE(attribution.account("shared", 3500), std::string("work"));
        // Not in the seated home: the rows and folders decide, as before.
        QCOMPARE(attribution.account("legacy", 2500), std::string("work"));
        QCOMPARE(attribution.account("legacy", 3500), std::string("main"));
    }

    // The seat history is kept per provider, oldest first, one row a moment.
    void storeKeepsTheSeatHistory() {
        const QTemporaryDir dir;
        SqliteStore store(dir.filePath("seats.db"));
        QVERIFY(store.ok());
        const auto add = [&store](const SeatChange &change) {
            return store.observeSeat(change.provider, [&change](const std::vector<SeatChange> &) {
                return std::vector<SeatChange>{change};
            });
        };
        QVERIFY(add({2000, "work", "claude"}));
        QVERIFY(add({0, "main", "claude"}));
        QVERIFY(add({2000, "other", "claude"}));  // the same moment: the first written is kept
        QVERIFY(add({5, "main", "other"}));
        const auto seats = store.seatChanges("claude");
        QCOMPARE(seats.size(), std::size_t(2));
        QCOMPARE(seats[0].account, std::string("main"));
        QCOMPARE(seats[1].account, std::string("work"));
        QCOMPARE(store.seatChanges("other").size(), std::size_t(1));
    }

    void uncalibratedFitUsesPriceRatios() {
        const Fit fit =
            Calibration::fit(claudeWindow("weekly"), Claude.prices, {}, {{0, "opus", 10}, {1, "haiku", 10}}, 0.5);
        QVERIFY(!fit.calibrated);
        QCOMPARE(fit.perUnit.at("opus") / fit.perUnit.at("haiku"), 5.0);
    }

    void readsStatusLineAndOmarchyReadings() {
        const QJsonObject statusLine = QJsonDocument::fromJson(StatusLineFixture).object();
        const auto readings = Readings::fromStatusLine(statusLine, 5);
        QCOMPARE(readings.size(), 2);
        QCOMPARE(readings[0].window, QString("session"));
        QCOMPARE(readings[0].percent, 42.3);
        QCOMPARE(readings[0].resetsAt, 1796000000000LL);
        QCOMPARE(readings[1].window, QString("weekly"));

        const QJsonObject record = QJsonDocument::fromJson(OmarchyFixture).object();
        const auto omarchy = ClaudePlan::fromRecord(record);
        QCOMPARE(omarchy.size(), 2);  // Top level: one account, two windows.
        QCOMPARE(omarchy[0].percent, 89.0);
        // Fable's own allowance is a window of its own.
        QCOMPARE(omarchy[1].window, QString("fable"));
        QCOMPARE(omarchy[1].percent, 94.0);
    }

    void recordsOnlyChangedReadings() {
        const QTemporaryDir dir;
        SqliteStore store(dir.filePath("allot.db"));
        QCOMPARE(ReadingService(store, "claude").record({reading(1000, "weekly", 10, 5000, "statusline")}), 1);
        QCOMPARE(ReadingService(store, "claude").record({reading(2000, "weekly", 10, 5000, "statusline")}), 0);
        QCOMPARE(ReadingService(store, "claude").record({reading(3000, "weekly", 10.1, 5000, "statusline")}), 1);
    }

    void reportSplitsTheOfficialPercentage() {
        const QTemporaryDir dir;
        const QString projects = dir.filePath("projects");
        const QDateTime now = QDateTime::fromString("2026-11-27T12:00:00Z", Qt::ISODate);
        write(projects + "/-work-a/s.jsonl", assistantLine("m1", "2026-11-27T11:00:00.000Z", 3000, "/work/a"));
        write(projects + "/-work-b/s.jsonl", assistantLine("m2", "2026-11-27T11:00:00.000Z", 1000, "/work/b"));
        SqliteStore store(dir.filePath("allot.db"));
        Scan(store, projects).scanAll();
        ReadingService(store, "claude")
            .record({reading(now.toMSecsSinceEpoch() - Hour, "weekly", 40, now.toMSecsSinceEpoch() + (24 * Hour),
                             "omarchy")});
        Budgets budgets;
        budgets.set("/work/a", Budget::of({{"weekly", 20}}));
        const Report r = ReportService(ClaudeProvider(), store, store, ProjectNames(GitWorkspace()),
                                       FakeClock(now.toMSecsSinceEpoch()))
                             .build(budgets);
        QVERIFY(r.window("weekly")->known);
        QCOMPARE(r.window("weekly")->current, 40.0);
        const ProjectUsage *a = r.find("/work/a/src");
        QVERIFY(a);
        QVERIFY(a->usage("weekly").percent > r.find("/work/b")->usage("weekly").percent);
        QVERIFY(qAbs(a->usage("weekly").percent + r.find("/work/b")->usage("weekly").percent - 40) < 1e-6);
        QCOMPARE(a->usage("weekly").state(), QString("over"));
        QVERIFY(!r.find("/elsewhere"));
    }

    // The daemon alerts once per project, window, and level. A window's reset
    // time drifts between readings, and new usage and readings, a restart (new
    // objects over the same database) and a recalibration must not repeat it.
    void notifiesOncePerWindow_data() {
        QTest::addColumn<QString>("window");
        // Qt Test stores its columns as Qt types: qint64 (long long), not std::int64_t (long).
        QTest::addColumn<qint64>("length");
        QTest::addColumn<double>("budget");
        QTest::addColumn<bool>("weeklyOnly");  // the budget is the weekly one and the window follows it
        QTest::newRow("weekly over") << "weekly" << 7LL * 24 * Hour << 20.0 << false;
        QTest::newRow("weekly near") << "weekly" << 7LL * 24 * Hour << 24.0 << false;
        QTest::newRow("session over") << "session" << qint64{5 * Hour} << 20.0 << false;
        QTest::newRow("session near") << "session" << qint64{5 * Hour} << 24.0 << false;
        QTest::newRow("session follows weekly, over") << "session" << qint64{5 * Hour} << 20.0 << true;
        QTest::newRow("session follows weekly, near") << "session" << qint64{5 * Hour} << 24.0 << true;
    }

    void notifiesOncePerWindow() {
        QFETCH(QString, window);
        QFETCH(qint64, length);    // NOLINT(misc-const-correctness): QFETCH declares it
        QFETCH(double, budget);    // NOLINT(misc-const-correctness): QFETCH declares it
        QFETCH(bool, weeklyOnly);  // NOLINT(misc-const-correctness): QFETCH declares it
        const QTemporaryDir dir;
        qputenv("ALLOT_CLAUDE_DIR", dir.filePath("claude").toUtf8());
        qputenv("ALLOT_STATE_DIR", dir.filePath("state").toUtf8());
        qputenv("ALLOT_CONFIG_DIR", dir.filePath("config").toUtf8());
        qputenv("ALLOT_OMARCHY_USAGE", dir.filePath("omarchy.json").toUtf8());
        qputenv("ALLOT_ACCOUNTS", dir.filePath("accounts.json").toUtf8());
        const QString transcript = dir.filePath("claude/projects/-work-a/s.jsonl");
        write(transcript, assistantLine("m0", "2026-11-27T11:00:00.000Z", 3000, "/work/a"));
        Budgets budgets;
        Budget b;
        b.setShare(weeklyOnly ? std::string("weekly") : toStd(window), budget);
        budgets.set("/work/a", b);

        FakeNotifier notifier;
        // The percent used by /work/a is the whole reading (it's the only project).
        const std::int64_t start = QDateTime::fromString("2026-11-27T12:00:00Z", Qt::ISODate).toMSecsSinceEpoch();
        const std::int64_t resets = start + length - Hour;
        const double percent = 22;  // 110% of a 20 budget (over), 92% of a 24 budget (near)
        int n = 0;
        // Each pass builds new objects over the same database, as a restart does.
        const auto pass = [&](std::int64_t now, std::int64_t resetsAt, double level) {
            SqliteStore store;
            ReadingService(store, "claude").record({reading(now - 1000, window, level, resetsAt, "statusline")});
            write(transcript,
                  assistantLine(QString("m%1").arg(++n),
                                QDateTime::fromMSecsSinceEpoch(now - 500).toUTC().toString("yyyy-MM-ddTHH:mm:ss.zzzZ"),
                                100, "/work/a"),
                  true);
            Scan(store, dir.filePath("claude/projects")).scanAll();
            const FakeClock clock(now);
            const ClaudeProvider claude;
            const GitWorkspace workspaces;
            const ProjectNames names(workspaces);
            const ReportService reports(claude, store, store, names, clock);
            NotificationService(claude, reports, store, notifier).notifyBudgets(budgets);
        };
        // Crossing the line, then many refreshes with more usage and readings
        // whose reset time drifts by seconds: one alert.
        for (int i = 0; i < 6; ++i)
            pass(start + (i * 60LL * 1000), resets + ((i % 3) * 7000LL) - 7000, percent + (i * 0.1));
        QCOMPARE(notifier.sent.size(), 1);
        // The next window: one more, and only one.
        const std::int64_t later = start + length + Hour;
        for (int i = 0; i < 4; ++i)
            pass(later + (i * 60LL * 1000), resets + length + ((i % 2) * 5000LL), percent + (i * 0.1));
        QCOMPARE(notifier.sent.size(), 2);
    }

    // Two `allot daemon` processes can run at once. Each tick opens its own
    // connection, so two threads ticking the same crossed window stand in for
    // them: exactly one alert may go out.
    void twoDaemonsNotifyOnce() {
        const QTemporaryDir dir;
        qputenv("ALLOT_CLAUDE_DIR", dir.filePath("claude").toUtf8());
        qputenv("ALLOT_STATE_DIR", dir.filePath("state").toUtf8());
        qputenv("ALLOT_CONFIG_DIR", dir.filePath("config").toUtf8());
        qputenv("ALLOT_OMARCHY_USAGE", dir.filePath("omarchy.json").toUtf8());
        qputenv("ALLOT_ACCOUNTS", dir.filePath("accounts.json").toUtf8());
        const std::int64_t now = QDateTime::fromString("2026-11-27T12:00:00Z", Qt::ISODate).toMSecsSinceEpoch();
        write(dir.filePath("claude/projects/-work-a/s.jsonl"),
              assistantLine("m1",
                            QDateTime::fromMSecsSinceEpoch(now - 500).toUTC().toString("yyyy-MM-ddTHH:mm:ss.zzzZ"), 100,
                            "/work/a"));
        Budgets budgets;
        budgets.set("/work/a", Budget::of({{"weekly", 20}}));
        {
            SqliteStore store;
            ReadingService(store, "claude")
                .record({reading(now - 1000, "weekly", 22, now + (24 * Hour), "statusline")});
        }
        QMutex lock;
        int sent = 0;
        const auto run = [&] {
            SqliteStore store;
            Scan(store, dir.filePath("claude/projects")).scanAll();
            const FakeClock clock(now);
            const ClaudeProvider claude;
            const GitWorkspace workspaces;
            const ProjectNames names(workspaces);
            const ReportService reports(claude, store, store, names, clock);
            FakeNotifier notifier;
            NotificationService(claude, reports, store, notifier).notifyBudgets(budgets);
            const QMutexLocker l(&lock);
            sent += static_cast<int>(notifier.sent.size());
        };
        auto first = QtConcurrent::run(run);
        auto second = QtConcurrent::run(run);
        first.waitForFinished();
        second.waitForFinished();
        QCOMPARE(sent, 1);
    }

    // Older accounts have no 5-hour window (the endpoint reports none, or
    // 0%), so it only shows with use in it; the weekly window always shows.
    void hidesTheFiveHourWindowWithoutUse() {
        WindowState session;
        session.spec = claudeWindow("session");
        QVERIFY(!session.shown());
        session.known = true;
        session.current = 0;
        QVERIFY(!session.shown());
        session.current = 12;
        QVERIFY(session.shown());
        WindowState weekly;
        weekly.spec = claudeWindow("weekly");
        weekly.known = true;
        weekly.current = 0;
        QVERIFY(weekly.shown());
        QCOMPARE(windowJson(session).value("shown").toBool(), true);
    }

    // Plans by their current names (Oct 30 2026: Max 20x became Ultra, Max
    // 5x became Max), and an upgrade wins over the login's older plan.
    void namesPlansTheWayAnthropicDoesNow() {
        QCOMPARE(ClaudeAccounts::planName(QJsonObject{{"planDisplayName", "Ultra"}}, "Pro"), QString("Ultra"));
        QCOMPARE(ClaudeAccounts::planName(QJsonObject{{"organizationRateLimitTier", "default_claude_max_20x"}}),
                 QString("Ultra"));
        QCOMPARE(ClaudeAccounts::planName(QJsonObject{{"userRateLimitTier", "default_claude_max_5x"}}), QString("Max"));
        QCOMPARE(ClaudeAccounts::planName(QJsonObject{{"organizationType", "claude_pro"}}), QString("Pro"));
        QCOMPARE(ClaudeAccounts::planName(QJsonObject{}, "Max 20x"), QString("Ultra"));
        QCOMPARE(ClaudeAccounts::planName(QJsonObject{}, "Max 5x"), QString("Max"));
        QCOMPARE(ClaudeAccounts::planName(QJsonObject{}, "Pro"), QString("Pro"));
    }

    // The file from before windows were declared keeps its keys: a budget is a
    // share per window id, and the old names are the first provider's ids.
    void readsAndWritesTheOldBudgetFormat() {
        const QTemporaryDir dir;
        const QString path = dir.filePath("budgets.json");
        write(path, R"({"projects":{"/work/a":{"weekly":25,"session":40,"fable":30},"/work/b":{"weekly":10}}})");
        Budgets budgets;
        QVERIFY(loadBudgets(budgets, path));
        QCOMPARE(budgets.get("/work/a").share("fable"), 30.0);
        QCOMPARE(budgets.get("/work/b").share("session"), -1.0);
        const QJsonObject json = budgetsJson(budgets).value("projects").toObject();
        QCOMPARE(json.value("/work/a").toObject(), (QJsonObject{{"weekly", 25}, {"session", 40}, {"fable", 30}}));
        QCOMPARE(json.value("/work/b").toObject(), (QJsonObject{{"weekly", 10}}));
        // Any window id a provider declares is kept as it is.
        budgets.set("/work/b", Budget::of({{"daily", 5}}));
        QVERIFY(saveBudgets(budgets, path));
        Budgets again;
        QVERIFY(loadBudgets(again, path));
        QCOMPARE(again.get("/work/b").share("daily"), 5.0);
    }

    // budgets.json can't be damaged by a save: a file with every key comes back
    // byte for byte, as the Qt-based writer before the std-only core wrote it
    // (its text is Qt's indented JSON, keys sorted). That writer read only the
    // keys it knows, so a key from a newer version was dropped on save; it
    // still is, and this pins that.
    void savedBudgetsKeepEveryKnownKeyAndDropUnknownOnes() {
        const QTemporaryDir dir;
        const QString path = dir.filePath("budgets.json");
        const QByteArray known = R"({
    "default": {
        "session": 50,
        "weekly": 20
    },
    "mergeOrder": [
        "/work/old-b",
        "/work/old-a"
    ],
    "merges": {
        "/work/old-a": "/work/a",
        "/work/old-b": "/work/a"
    },
    "names": {
        "/work/a": "Alpha",
        "/work/b": "Beta"
    },
    "projects": {
        "/work/a": {
            "session": 40,
            "weekly": 25
        },
        "/work/b": {
            "weekly": 10
        }
    },
    "reserve": {
        "session": 5,
        "weekly": 10
    },
    "reserveUsers": [
        "/work/a",
        "/work/b"
    ]
}
)";
        write(path, known);
        Budgets budgets;
        QVERIFY(loadBudgets(budgets, path));
        QVERIFY(saveBudgets(budgets, path));
        QFile saved(path);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), known);

        // A key this version doesn't know is not carried over (as before).
        QByteArray future = known;
        future.replace("{\n    \"default\"", "{\n    \"futureKey\": {\"x\": 1},\n    \"default\"");
        write(path, future);
        Budgets again;
        QVERIFY(loadBudgets(again, path));
        QVERIFY(saveBudgets(again, path));
        QFile resaved(path);
        QVERIFY(resaved.open(QIODevice::ReadOnly));
        QCOMPARE(resaved.readAll(), known);
    }

    // Names are user text and were trimmed with Unicode rules: the edge does
    // that, the core trims ASCII.
    void namesAreTrimmedWithUnicodeRulesAtTheEdge() {
        const QTemporaryDir dir;
        const QString path = dir.filePath("budgets.json");
        write(path, QString::fromUtf8(R"({"names":{"/a":"  plain  ","/b":"　　Wide　","/c":" ",
                                  "/d":"  　"}})")
                        .toUtf8());
        Budgets budgets;
        QVERIFY(loadBudgets(budgets, path));
        QCOMPARE(budgets.name("/a"), std::string("plain"));
        QCOMPARE(budgets.name("/b"), std::string("Wide"));
        QCOMPARE(budgets.name("/c"), std::string());  // only a no-break space: blank
        QCOMPARE(budgets.name("/d"), std::string());
        QCOMPARE(budgets.names().size(), std::size_t(2));
    }

    // The reserve users are a set: the file's order doesn't decide equality.
    // The merge order is a sequence: it does.
    void reserveUsersIgnoreFileOrderButMergeOrderDoesNot() {
        BudgetsData one;
        one.reserveUsers = {"/b", "/a"};
        one.merges = {{"/x", "/a"}, {"/y", "/a"}};
        one.mergeOrder = {"/x", "/y"};
        BudgetsData other = one;
        other.reserveUsers = {"/a", "/b"};
        Budgets first;
        first.load(one);
        Budgets second;
        second.load(other);
        QVERIFY(first == second);
        QCOMPARE(first.reserveUsers(), (std::vector<std::string>{"/a", "/b"}));
        first.setReserveUser("/c", true);
        first.setReserveUser("/0", true);
        QCOMPARE(first.reserveUsers(), (std::vector<std::string>{"/0", "/a", "/b", "/c"}));
        other.mergeOrder = {"/y", "/x"};
        Budgets reordered;
        reordered.load(other);
        QVERIFY(!(second == reordered));
    }

    void budgetsRoundTripAtomically() {
        const QTemporaryDir dir;
        Budgets budgets;
        budgets.set("/work/a", Budget::of({{"weekly", 25}, {"session", 40}}));
        QVERIFY(saveBudgets(budgets, dir.filePath("nested/budgets.json")));
        Budgets loaded;
        QVERIFY(loadBudgets(loaded, dir.filePath("nested/budgets.json")));
        QCOMPARE(loaded.get("/work/a").share("weekly"), 25.0);
        QCOMPARE(loaded.get("/work/a").share("session"), 40.0);
        loaded.set("/work/a", {});
        QVERIFY(!loaded.get("/work/a").isSet());
    }

    static Reading poolReading(const std::string &account, const std::string &window, double percent, std::int64_t ts,
                               std::int64_t resetsAt = 0) {
        Reading r;
        r.provider = "p";
        r.account = account;
        r.window = window;
        r.percent = percent;
        r.ts = ts;
        r.resetsAt = resetsAt;
        r.source = "test";
        return r;
    }

    // A pool is an account's latest reading of each window: the tightest
    // window sets its headroom, a passed reset frees it, and only a fresh
    // pool is recommended.
    void poolsFollowTheTightestLatestWindow() {
        const std::int64_t now = 1'000'000'000;
        const std::vector<Reading> readings{
            poolReading("main", "week", 90, now - 500),  // older: replaced
            poolReading("main", "week", 40, now - 100),
            poolReading("main", "day", 70, now - 100),
            poolReading("work", "week", 99, now - 100, now - 1),  // reset already
            poolReading("old", "week", 0, now - 10'000),
            poolReading("", "week", 0, now - 100),  // no account: no pool
        };
        const std::vector<Pool> pools = poolsOf(readings, {{"main", "personal"}}, now, 5'000);
        QCOMPARE(pools.size(), std::size_t{3});
        QCOMPARE(pools[0].id, std::string("p-old"));
        QVERIFY(!pools[0].fresh);
        QCOMPARE(pools[1].id, std::string("p-personal"));
        QCOMPARE(pools[1].tightest, std::string("day"));
        QCOMPARE(pools[1].headroom, 30.0);
        QCOMPARE(pools[2].id, std::string("p-work"));
        QCOMPARE(pools[2].headroom, 100.0);
        QCOMPARE(recommendedPool(pools), std::string("p-work"));
        QCOMPARE(recommendedPool({pools[0]}), std::string());

        // The hub's database can change how long a reading stays fresh.
        FakeHubStore store;
        store.latest = readings;
        const FakeClock clock(now);
        const HubService hub(store, clock);
        QCOMPARE(hub.pools().freshFor, HubService::FreshFor);
        store.fresh = 1;
        QCOMPARE(hub.pools().recommended, std::string());
    }

    // Windows with as much left are told apart by what they say of the plan,
    // not by their names: a running one first, then the primary.
    void aTieForTheTightestWindowGoesToTheActiveThenThePrimary() {
        const std::int64_t now = 1'800'000'000'000;
        const ProviderInfo claude = ClaudeProvider::describe();
        const auto tightest = [&claude](const std::vector<std::tuple<std::string, double, std::int64_t>> &windows) {
            std::vector<Reading> readings;
            readings.reserve(windows.size());
            for (const auto &[window, percent, resetsAt] : windows) {
                Reading r = poolReading("a", window, percent, now - 1'000, resetsAt);
                r.provider = claude.id;
                readings.push_back(r);
            }
            const std::vector<Pool> pools = poolsOf(readings, {}, now, Hour, {claude});
            return pools.size() == 1 ? pools[0].tightest : std::string("not one pool");
        };
        const std::int64_t running = now + Hour;
        const std::int64_t reset = now - 1;
        // Both running: the primary one.
        QCOMPARE(tightest({{"fable", 0, running}, {"weekly", 0, running}}), std::string("weekly"));
        // A running one before one that has reset or not started, even the primary.
        QCOMPARE(tightest({{"fable", 80, reset}, {"session", 0, running}}), std::string("session"));
        QCOMPARE(tightest({{"fable", 0, 0}, {"session", 0, running}, {"weekly", 0, 0}}), std::string("session"));
        // Neither running: the primary one.
        QCOMPARE(tightest({{"fable", 0, 0}, {"weekly", 0, 0}}), std::string("weekly"));
        // The least left still comes first, running and primary or not.
        QCOMPARE(tightest({{"fable", 1, running}, {"weekly", 0, running}}), std::string("fable"));
        QCOMPARE(tightest({{"fable", 1, 0}, {"weekly", 0, running}}), std::string("fable"));
    }

    static PoolWindow readWindow(const std::string &window, double percent, std::int64_t resetsAt, std::int64_t at) {
        PoolWindow w;
        w.window = window;
        w.percent = percent;
        w.resetsAt = resetsAt;
        w.at = at;
        return w;
    }

    static Reading fakeReading(const std::string &account, const std::string &window, double percent,
                               std::int64_t resetsAt) {
        Reading r = poolReading(account, window, percent, 1'000, resetsAt);
        r.provider = "fake";
        return r;
    }

    // A pool nobody has read since its windows reset is known to be unused:
    // fresh, with all its room. One still running in the stale reading isn't.
    void aPoolIsFreshOnceItsWindowsHaveReset() {
        const std::int64_t now = 1'800'000'000'000;
        const FakeProvider fake;
        const auto old = [](const std::string &account, const std::string &window, double percent,
                            std::int64_t resetsAt) {
            Reading r = fakeReading(account, window, percent, resetsAt);
            r.ts = now - (8 * Hour);
            return r;
        };
        const std::vector<Reading> readings{
            old("a", "fake.week", 100, now - Hour), old("a", "fake.day", 100, now - Hour),
            old("b", "fake.week", 100, now - Hour), old("b", "fake.day", 20, now + Hour),
            old("c", "fake.week", 100, now - Hour), old("c", "fake.day", 0, 0),
            old("d", "fake.week", 100, now + Hour), old("d", "fake.day", 100, now - Hour),
            old("e", "fake.day", 100, now - Hour),
        };
        const std::vector<Pool> pools = poolsOf(readings, {}, now, 6 * Hour, {fake.info()});
        QCOMPARE(pools.size(), std::size_t{5});
        QVERIFY(pools[0].fresh);
        QCOMPARE(pools[0].headroom, 100.0);
        QCOMPARE(pools[0].updatedAt, now - (8 * Hour));
        QVERIFY(!pools[1].fresh);
        QVERIFY(pools[2].fresh);
        QVERIFY(!pools[3].fresh);
        QVERIFY(!pools[4].fresh);  // no primary window reset
    }

    // A window's pace is how far its use is ahead of the time gone in it:
    // within 5 points is on pace, more than 15 ahead (or used up) critical.
    void aPaceIsHowFarUseIsAheadOfTime() {
        QCOMPARE(paceStatusOf(50, 0), PaceStatus::On);
        QCOMPARE(paceStatusOf(45, -5), PaceStatus::On);
        QCOMPARE(paceStatusOf(44.9, -5.1), PaceStatus::Under);
        QCOMPARE(paceStatusOf(55, 5), PaceStatus::On);
        QCOMPARE(paceStatusOf(55.1, 5.1), PaceStatus::Over);
        QCOMPARE(paceStatusOf(65, 15), PaceStatus::Over);
        QCOMPARE(paceStatusOf(65.1, 15.1), PaceStatus::Critical);
        QCOMPARE(paceStatusOf(100, -1), PaceStatus::Critical);
        QCOMPARE(std::string(paceStatusName(PaceStatus::Idle)), std::string("idle"));
        QCOMPARE(std::string(paceStatusName(PaceStatus::Under)), std::string("under"));
        QCOMPARE(std::string(paceStatusName(PaceStatus::On)), std::string("on"));
        QCOMPARE(std::string(paceStatusName(PaceStatus::Over)), std::string("over"));
        QCOMPARE(std::string(paceStatusName(PaceStatus::Critical)), std::string("critical"));
    }

    // Each window of a pool is labelled and paced as its provider declares
    // it; one that has reset, hasn't started, or isn't declared is idle.
    void poolWindowsArePacedByTheirDeclaration() {
        const std::int64_t now = 1'800'000'000'000;
        const FakeProvider fake;
        const std::vector<Reading> readings{
            fakeReading("a", "fake.day", 50, now + (12 * Hour)),    // half the day gone, half used
            fakeReading("a", "fake.week", 80, now + (84 * Hour)),   // half the week gone, 80% used
            fakeReading("b", "fake.day", 70, now - 1),              // reset
            fakeReading("b", "fake.week", 10, 0),                   // not started
            fakeReading("c", "mystery", 30, now + Hour),            // not declared
            fakeReading("d", "fake.day", 44.9, now + (12 * Hour)),  // behind
            fakeReading("e", "fake.day", 55.1, now + (12 * Hour)),  // ahead
            fakeReading("f", "fake.day", 100, now + (23 * Hour)),   // used up early
        };
        const std::vector<Pool> pools = poolsOf(readings, {}, now, Hour, {fake.info()});
        QCOMPARE(pools.size(), std::size_t{6});
        const auto window = [&pools](const std::string &pool, const std::string &id) {
            for (const Pool &p : pools)
                for (const PoolWindow &w : p.windows)
                    if (p.id == pool && w.window == id)
                        return w;
            return PoolWindow{};
        };
        const PoolWindow day = window("fake-a", "fake.day");
        QCOMPARE(day.label, std::string("day"));
        QCOMPARE(day.shortLabel, std::string("d"));
        QVERIFY(!day.primary);
        QCOMPARE(day.remaining, 50.0);
        QCOMPARE(day.lengthSeconds.value_or(0), std::int64_t{86'400});
        QVERIFY(day.active);
        QCOMPARE(day.startedAt.value_or(0), now - (12 * Hour));
        QCOMPARE(day.pacePercent.value_or(-1), 50.0);
        QCOMPARE(day.paceDelta.value_or(-1), 0.0);
        QCOMPARE(day.paceStatus, PaceStatus::On);
        const PoolWindow week = window("fake-a", "fake.week");
        QVERIFY(week.primary);
        QCOMPARE(week.shortLabel, std::string("wk"));
        QCOMPARE(week.paceDelta.value_or(0), 30.0);
        QCOMPARE(week.paceStatus, PaceStatus::Critical);

        const PoolWindow reset = window("fake-b", "fake.day");
        QCOMPARE(reset.percent, 0.0);
        QCOMPARE(reset.remaining, 100.0);
        QVERIFY(!reset.active);
        QCOMPARE(reset.lengthSeconds.value_or(0), std::int64_t{86'400});
        QVERIFY(!reset.startedAt && !reset.pacePercent && !reset.paceDelta);
        QCOMPARE(reset.paceStatus, PaceStatus::Idle);
        const PoolWindow unstarted = window("fake-b", "fake.week");
        QCOMPARE(unstarted.percent, 10.0);
        QVERIFY(!unstarted.active);
        QVERIFY(!unstarted.startedAt && !unstarted.pacePercent && !unstarted.paceDelta);
        QCOMPARE(unstarted.paceStatus, PaceStatus::Idle);
        const PoolWindow mystery = window("fake-c", "mystery");
        QCOMPARE(mystery.label, std::string("mystery"));
        QCOMPARE(mystery.shortLabel, std::string("mystery"));
        QVERIFY(!mystery.primary);
        QVERIFY(mystery.active);
        QVERIFY(!mystery.lengthSeconds && !mystery.startedAt && !mystery.pacePercent && !mystery.paceDelta);
        QCOMPARE(mystery.paceStatus, PaceStatus::Idle);
        QCOMPARE(window("fake-d", "fake.day").paceStatus, PaceStatus::Under);
        QCOMPARE(window("fake-e", "fake.day").paceStatus, PaceStatus::Over);
        QCOMPARE(window("fake-f", "fake.day").paceStatus, PaceStatus::Critical);
        QCOMPARE(window("fake-f", "fake.day").remaining, 0.0);

        // Without declarations every window is named by its id and idle.
        const std::vector<Pool> bare = poolsOf(readings, {}, now, Hour);
        QCOMPARE(bare[0].windows[0].label, bare[0].windows[0].window);
        QCOMPARE(bare[0].windows[0].paceStatus, PaceStatus::Idle);
        QVERIFY(!bare[0].windows[0].lengthSeconds);

        // The hub paces by the providers it was given.
        FakeHubStore store;
        store.latest = readings;
        const FakeClock clock(now);
        const HubService hub(store, clock, {fake.info()});
        QCOMPARE(hub.pools().pools[0].windows[0].paceStatus, PaceStatus::On);
    }

    // GET /v1/pools' windows carry the pace, with null where there is none,
    // beside the fields they always had.
    void poolsJsonCarriesThePace() {
        const std::int64_t now = 1'800'000'000'000;
        const FakeProvider fake;
        HubService::PoolsAnswer answer;
        answer.at = now;
        answer.freshFor = Hour;
        answer.pools = poolsOf({fakeReading("a", "fake.day", 60, now + (12 * Hour)), fakeReading("a", "odd", 5, 0)}, {},
                               now, Hour, {fake.info()});
        const QJsonObject json = poolsJson(answer);
        const QJsonArray windows = json.value("pools").toArray().at(0).toObject().value("windows").toArray();
        QCOMPARE(windows.size(), 2);
        const QJsonObject day = windows.at(0).toObject();
        QCOMPARE(day.value("window").toString(), QString("fake.day"));
        QCOMPARE(day.value("percent").toDouble(), 60.0);
        QCOMPARE(day.value("resetsAt").toInteger(), now + (12 * Hour));
        QCOMPARE(day.value("at").toInteger(), qint64{1'000});
        QCOMPARE(day.value("label").toString(), QString("day"));
        QCOMPARE(day.value("shortLabel").toString(), QString("d"));
        QCOMPARE(day.value("primary").toBool(true), false);
        QCOMPARE(day.value("remaining").toDouble(), 40.0);
        QCOMPARE(day.value("lengthSeconds").toInteger(), qint64{86'400});
        QCOMPARE(day.value("active").toBool(), true);
        QCOMPARE(day.value("startedAt").toInteger(), now - (12 * Hour));
        QCOMPARE(day.value("pacePercent").toDouble(), 50.0);
        QCOMPARE(day.value("paceDelta").toDouble(), 10.0);
        QCOMPARE(day.value("paceStatus").toString(), QString("over"));
        const QJsonObject odd = windows.at(1).toObject();
        QCOMPARE(odd.value("label").toString(), QString("odd"));
        QCOMPARE(odd.value("active").toBool(true), false);
        for (const char *field : {"resetsAt", "lengthSeconds", "startedAt", "pacePercent", "paceDelta"})
            QVERIFY2(odd.value(field).isNull(), field);
        QCOMPARE(odd.value("paceStatus").toString(), QString("idle"));
        QCOMPARE(json.value("freshForSeconds").toInteger(), qint64{3600});
    }

    // An OIDC token is taken when it is signed (RS256 or ES256) by a key of
    // the issuer's, from it, for this hub, and current; nothing else is.
    void oidcTokensAreVerified() {
        TestIssuer issuer;
        OidcVerifier verifier(TestIssuer::config(), issuer.fetcher, issuer.clock);
        QString error;
        QVERIFY2(verifier.refresh(&error), qPrintable(error));
        QCOMPARE(verifier.keyCount(), std::size_t{2});
        const auto takes = [&verifier](const QByteArray &token) { return verifier.verify(token).valid; };

        const OidcVerifier::Result rsa = verifier.verify(issuer.rsa.token(TestIssuer::claims()));
        QVERIFY2(rsa.valid, qPrintable(rsa.error));
        QCOMPARE(rsa.subject, QString("kaz"));
        QVERIFY(takes(issuer.ec.token(TestIssuer::claims({{"aud", QJsonArray{"other", "scope"}}}))));
        // No kid: any key of its kind may have signed it.
        QVERIFY(takes(issuer.ec.token(TestIssuer::claims(), {{"kid", QJsonValue::Null}})));

        // Changed after signing, or signed by somebody else.
        const QByteArray good = issuer.rsa.token(TestIssuer::claims());
        const QList<QByteArray> parts = good.split('.');
        const QByteArray other = issuer.rsa.token(TestIssuer::claims({{"sub", "root"}}));
        QVERIFY(!takes(parts[0] + '.' + other.split('.')[1] + '.' + parts[2]));
        QByteArray flipped = good;
        flipped[flipped.size() - 3] = flipped[flipped.size() - 3] == 'A' ? 'B' : 'A';
        QVERIFY(!takes(flipped));
        const TestSigner stranger("rsa-1", "RS256");
        QVERIFY(!takes(stranger.token(TestIssuer::claims())));
        const OidcVerifier::Result forged = verifier.verify(stranger.token(TestIssuer::claims()));
        QVERIFY2(forged.error.contains("isn't signed by"), qPrintable(forged.error));

        // Only RS256 and ES256, and keys that say they are for them.
        QVERIFY(!takes(base64url(R"({"alg":"none"})") + '.' + parts[1] + '.'));
        QVERIFY(!takes(base64url(R"({"alg":"none"})") + '.' + parts[1] + '.' + parts[2]));
        QVERIFY(!takes(base64url(R"({"alg":"HS256","kid":"rsa-1"})") + '.' + parts[1] + '.' + parts[2]));
        QVERIFY(!takes(issuer.rsa.token(TestIssuer::claims(), {{"alg", "ES256"}})));
        QVERIFY(!takes(issuer.rsa.token(TestIssuer::claims(), {{"kid", "ec-1"}})));

        // The claims.
        QVERIFY(!takes(issuer.rsa.token(TestIssuer::claims({{"iss", "https://issuer.example"}}))));
        QVERIFY(!takes(issuer.rsa.token(TestIssuer::claims({{"aud", "elsewhere"}}))));
        QVERIFY(!takes(issuer.rsa.token(TestIssuer::claims({{"aud", QJsonArray{"elsewhere"}}}))));
        QVERIFY(!takes(issuer.rsa.token(TestIssuer::claims({{"aud", QJsonArray{"allot-hub", 3}}}))));
        QVERIFY(!takes(issuer.rsa.token(TestIssuer::claims({{"aud", QJsonValue::Null}}))));
        QVERIFY(!takes(issuer.rsa.token(TestIssuer::claims({{"exp", QJsonValue::Null}}))));
        QVERIFY(!takes(issuer.rsa.token(TestIssuer::claims({{"exp", "never"}}))));
        const OidcVerifier::Result expired =
            verifier.verify(issuer.rsa.token(TestIssuer::claims({{"exp", TestIssuer::NowSeconds - 120}})));
        QCOMPARE(expired.error, QString("The token has expired"));
        // A clock a little behind the issuer's still takes it.
        QVERIFY(takes(issuer.rsa.token(TestIssuer::claims({{"exp", TestIssuer::NowSeconds - 30}}))));
        QVERIFY(takes(issuer.rsa.token(TestIssuer::claims({{"nbf", TestIssuer::NowSeconds + 30}}))));
        QVERIFY(!takes(issuer.rsa.token(TestIssuer::claims({{"nbf", TestIssuer::NowSeconds + 120}}))));
        QVERIFY(!takes(issuer.rsa.token(TestIssuer::claims({{"nbf", "now"}}))));

        // What isn't a JWT at all.
        QVERIFY(!takes(""));
        QVERIFY(!takes("a.b"));
        QVERIFY(!takes(good + ".x"));
        QVERIFY(!takes(parts[0] + "=." + parts[1] + '.' + parts[2]));
        QVERIFY(!takes(base64url("[]") + '.' + parts[1] + '.' + parts[2]));
        QVERIFY(!takes(issuer.rsa.token(TestIssuer::claims({{"pad", QString(17LL * 1024, 'x')}}))));
        QVERIFY(!takes(issuer.rsa.token(TestIssuer::claims(), {{"kid", 7}})));
    }

    // The keys come from discovery, or straight from a URL given; an unknown
    // key fetches them again, at most every 30 seconds; the last ones fetched
    // are kept in a file for the next start.
    void oidcKeysFollowTheIssuer() {
        TestIssuer issuer;
        const QTemporaryDir dir;
        OidcConfig config = TestIssuer::config();
        config.jwksCacheFile = dir.filePath("jwks.json");
        OidcVerifier verifier(config, issuer.fetcher, issuer.clock);
        // Cold: the first token fetches them.
        QVERIFY(!verifier.loadCache());
        QVERIFY(verifier.verify(issuer.rsa.token(TestIssuer::claims())).valid);
        QCOMPARE(issuer.fetcher.asked["https://issuer.example/jwks"], 1);
        QVERIFY(QFile::exists(config.jwksCacheFile));

        // Rotated: a new key is fetched once, and not again within the cooldown.
        const TestSigner rotated("rsa-2", "RS256");
        QVERIFY(!verifier.verify(rotated.token(TestIssuer::claims())).valid);
        QCOMPARE(issuer.fetcher.asked["https://issuer.example/jwks"], 1);
        issuer.clock.set(TestIssuer::Now + OidcVerifier::Cooldown);
        QVERIFY(!verifier.verify(rotated.token(TestIssuer::claims())).valid);
        QCOMPARE(issuer.fetcher.asked["https://issuer.example/jwks"], 2);
        issuer.fetcher.bodies["https://issuer.example/jwks"] = jwksOf({&issuer.rsa, &rotated});
        QVERIFY(!verifier.verify(rotated.token(TestIssuer::claims())).valid);
        QCOMPARE(issuer.fetcher.asked["https://issuer.example/jwks"], 2);
        issuer.clock.set(TestIssuer::Now + (2 * OidcVerifier::Cooldown));
        QVERIFY(verifier.verify(rotated.token(TestIssuer::claims())).valid);
        QCOMPARE(issuer.fetcher.asked["https://issuer.example/jwks"], 3);
        // Discovery is asked once; the keys' URL is kept.
        QCOMPARE(issuer.fetcher.asked["https://issuer.example/.well-known/openid-configuration"], 1);

        QString error;
        // The next start, with the issuer away, has the last keys fetched.
        FakeFetcher away;
        OidcVerifier restarted(config, away, issuer.clock);
        QVERIFY(restarted.loadCache());
        QCOMPARE(restarted.keyCount(), std::size_t{2});
        QVERIFY(restarted.verify(rotated.token(TestIssuer::claims())).valid);
        QVERIFY(!restarted.refresh(&error));
        QVERIFY2(error.contains("no answer"), qPrintable(error));
        // Kept for another issuer, or by an older hub with no issuer: not taken.
        OidcConfig elsewhere = config;
        elsewhere.issuer = "https://other.example/";
        OidcVerifier stranger(elsewhere, away, issuer.clock);
        QVERIFY(!stranger.loadCache());
        QCOMPARE(stranger.keyCount(), std::size_t{0});
        OidcConfig pinned = config;
        pinned.jwksUrl = "https://issuer.example/jwks";
        OidcVerifier repinned(pinned, away, issuer.clock);
        QVERIFY(!repinned.loadCache());
        QFile legacy(dir.filePath("legacy.json"));
        QVERIFY(legacy.open(QIODevice::WriteOnly) && legacy.write(jwksOf({&issuer.rsa})) > 0);
        legacy.close();
        OidcConfig old = config;
        old.jwksCacheFile = legacy.fileName();
        OidcVerifier unbound(old, away, issuer.clock);
        QVERIFY(!unbound.loadCache());

        // A URL given skips discovery.
        TestIssuer direct;
        direct.fetcher.bodies["https://keys.example/set"] = jwksOf({&direct.ec});
        OidcConfig given = TestIssuer::config();
        given.jwksUrl = "https://keys.example/set";
        OidcVerifier straight(given, direct.fetcher, direct.clock);
        QVERIFY2(straight.refresh(&error), qPrintable(error));
        QVERIFY(direct.fetcher.asked.count("https://issuer.example/.well-known/openid-configuration") == 0);
        QVERIFY(straight.verify(direct.ec.token(TestIssuer::claims())).valid);

        // One refresh at a time: a token checked while the keys are being
        // fetched doesn't fetch them again.
        TestIssuer busy;
        OidcVerifier guarded(TestIssuer::config(), busy.fetcher, busy.clock);
        bool nested = true;
        bool once = false;
        busy.fetcher.during = [&guarded, &nested, &once] {
            if (std::exchange(once, true))
                return;
            QString inner;
            nested = guarded.refresh(&inner);
        };
        QVERIFY2(guarded.refresh(&error), qPrintable(error));
        QVERIFY(!nested);
    }

    // A key set is the issuer's word: one that lists no key (or none usable)
    // withdraws the keys, also from the cache; one that can't be had or
    // read leaves them as they were.
    void oidcKeySetsWithdrawKeys() {
        TestIssuer issuer;
        const QTemporaryDir dir;
        OidcConfig config = TestIssuer::config();
        config.jwksCacheFile = dir.filePath("jwks.json");
        OidcVerifier verifier(config, issuer.fetcher, issuer.clock);
        QString error;
        QVERIFY2(verifier.refresh(&error), qPrintable(error));
        const QByteArray token = issuer.rsa.token(TestIssuer::claims());
        QVERIFY(verifier.verify(token).valid);

        issuer.fetcher.bodies["https://issuer.example/jwks"] = "not json";
        QVERIFY(!verifier.refresh(&error));
        QVERIFY(verifier.verify(token).valid);
        issuer.fetcher.bodies["https://issuer.example/jwks"] = R"({"no": "keys"})";
        QVERIFY(!verifier.refresh(&error));
        QVERIFY(verifier.verify(token).valid);
        issuer.fetcher.bodies.erase("https://issuer.example/jwks");
        issuer.fetcher.bodies.erase("https://issuer.example/.well-known/openid-configuration");
        QVERIFY(!verifier.refresh(&error));
        QCOMPARE(verifier.keyCount(), std::size_t{2});

        TestIssuer withdrawn;
        withdrawn.fetcher.bodies["https://issuer.example/jwks"] = R"({"keys": []})";
        OidcVerifier emptied(config, withdrawn.fetcher, withdrawn.clock);
        QVERIFY(emptied.loadCache());
        QCOMPARE(emptied.keyCount(), std::size_t{2});
        error.clear();
        QVERIFY2(emptied.refresh(&error), qPrintable(error));
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(emptied.keyCount(), std::size_t{0});
        QVERIFY(!emptied.verify(token).valid);
        // The next start doesn't bring them back.
        OidcVerifier restarted(config, withdrawn.fetcher, withdrawn.clock);
        QVERIFY(restarted.loadCache());
        QCOMPARE(restarted.keyCount(), std::size_t{0});

        // Only keys of a kind allot doesn't verify with: withdrawn too, and said.
        TestIssuer odd;
        OidcVerifier unusable(TestIssuer::config(), odd.fetcher, odd.clock);
        QVERIFY2(unusable.refresh(&error), qPrintable(error));
        odd.fetcher.bodies["https://issuer.example/jwks"] = R"({"keys": [{"kty": "oct", "k": "c2VjcmV0"}]})";
        QVERIFY(unusable.refresh(&error));
        QVERIFY2(error.contains("no RS256 or ES256"), qPrintable(error));
        QCOMPARE(unusable.keyCount(), std::size_t{0});
    }

    // Discovery is the issuer's own document, naming it exactly and keys
    // over https; a discovered keys' URL that stops answering is looked up
    // again, one given isn't.
    void oidcDiscoveryIsTheIssuers() {
        QString error;
        TestIssuer impostor;
        impostor.fetcher.bodies["https://issuer.example/.well-known/openid-configuration"] =
            R"({"issuer": "https://issuer.example", "jwks_uri": "https://issuer.example/jwks"})";
        OidcVerifier fooled(TestIssuer::config(), impostor.fetcher, impostor.clock);
        QVERIFY(!fooled.refresh(&error));
        QVERIFY2(error.contains("another issuer"), qPrintable(error));
        QCOMPARE(impostor.fetcher.asked.count("https://issuer.example/jwks"), std::size_t{0});

        TestIssuer plain;
        plain.fetcher.bodies["https://issuer.example/.well-known/openid-configuration"] =
            R"({"issuer": "https://issuer.example/", "jwks_uri": "http://issuer.example/jwks"})";
        plain.fetcher.bodies["http://issuer.example/jwks"] = jwksOf({&plain.rsa});
        OidcVerifier cleartext(TestIssuer::config(), plain.fetcher, plain.clock);
        QVERIFY(!cleartext.refresh(&error));
        QVERIFY2(error.contains("https jwks_uri"), qPrintable(error));
        QCOMPARE(plain.fetcher.asked.count("http://issuer.example/jwks"), std::size_t{0});

        TestIssuer moving;
        OidcVerifier follower(TestIssuer::config(), moving.fetcher, moving.clock);
        QVERIFY2(follower.refresh(&error), qPrintable(error));
        moving.fetcher.bodies.erase("https://issuer.example/jwks");
        moving.fetcher.bodies["https://issuer.example/.well-known/openid-configuration"] =
            R"({"issuer": "https://issuer.example/", "jwks_uri": "https://issuer.example/jwks2"})";
        moving.fetcher.bodies["https://issuer.example/jwks2"] = jwksOf({&moving.ec});
        QVERIFY2(follower.refresh(&error), qPrintable(error));
        QCOMPARE(follower.keyCount(), std::size_t{1});
        QCOMPARE(moving.fetcher.asked["https://issuer.example/.well-known/openid-configuration"], 2);
        QVERIFY(follower.verify(moving.ec.token(TestIssuer::claims())).valid);

        TestIssuer fixed;
        OidcConfig given = TestIssuer::config();
        given.jwksUrl = "https://issuer.example/jwks";
        OidcVerifier pinned(given, fixed.fetcher, fixed.clock);
        QVERIFY2(pinned.refresh(&error), qPrintable(error));
        fixed.fetcher.bodies.erase("https://issuer.example/jwks");
        QVERIFY(!pinned.refresh(&error));
        QCOMPARE(fixed.fetcher.asked.count("https://issuer.example/.well-known/openid-configuration"), std::size_t{0});
        QCOMPARE(pinned.keyCount(), std::size_t{2});
    }

    // A token with a critical header extension isn't taken (none is known);
    // one whose key may be among the keys being fetched right now is worth
    // asking again, and nothing else is.
    void oidcTokensMayBeRetried() {
        TestIssuer issuer;
        OidcVerifier verifier(TestIssuer::config(), issuer.fetcher, issuer.clock);
        QString error;
        QVERIFY2(verifier.refresh(&error), qPrintable(error));
        const OidcVerifier::Result critical =
            verifier.verify(issuer.rsa.token(TestIssuer::claims(), {{"crit", QJsonArray{"exp"}}}));
        QVERIFY(!critical.valid);
        QVERIFY2(critical.error.contains("critical"), qPrintable(critical.error));
        QVERIFY(!critical.retryable);

        const TestSigner rotated("rsa-2", "RS256");
        const OidcVerifier::Result unknown = verifier.verify(rotated.token(TestIssuer::claims()));
        QVERIFY(!unknown.valid && !unknown.retryable);
        OidcVerifier::Result meanwhile;
        OidcVerifier::Result forged;
        issuer.clock.set(TestIssuer::Now + OidcVerifier::Cooldown);
        issuer.fetcher.during = [&] {
            meanwhile = verifier.verify(rotated.token(TestIssuer::claims()));
            forged = verifier.verify(rotated.token(TestIssuer::claims(), {{"kid", "rsa-1"}}));
        };
        QVERIFY2(verifier.refresh(&error), qPrintable(error));
        QVERIFY(!meanwhile.valid && meanwhile.retryable);
        // A key it has, and a signature that doesn't fit: no use asking again.
        QVERIFY(!forged.valid && !forged.retryable);
    }

    // The keys over the network: discovery and the key set from an issuer
    // on this machine, over HTTPS with an authority of its own that is
    // trusted only when given; an answer that isn't 2xx is no key set.
    void oidcKeysAreFetchedOverHttps() {
        const QTemporaryDir dir;
        QVERIFY(makeCertificate(dir, "issuer-ca"));
        QVERIFY(makeCertificate(dir, "issuer", "issuer-ca", "IP:127.0.0.1"));
        const TestSigner rsa("rsa-1", "RS256");
        QHttpServer http;
        QString base;
        http.route("/.well-known/openid-configuration", [&base] {
            return QHttpServerResponse(QJsonObject{{"issuer", base + "/"}, {"jwks_uri", base + "/keys"}});
        });
        const QByteArray jwks = jwksOf({&rsa});
        http.route("/keys", [&jwks] { return QHttpServerResponse("application/json", jwks); });
        QFile keyFile(dir.filePath("issuer.key"));
        QVERIFY(keyFile.open(QIODevice::ReadOnly));
        QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
        tls.setLocalCertificateChain(QSslCertificate::fromPath(dir.filePath("issuer.crt")));
        tls.setPrivateKey(QSslKey(keyFile.readAll(), QSsl::Ec));
        auto *server = new QSslServer(&http);
        server->setSslConfiguration(tls);
        QVERIFY(server->listen(QHostAddress::LocalHost, 0) && http.bind(server));
        base = QString("https://127.0.0.1:%1").arg(server->serverPort());

        OidcConfig config = TestIssuer::config();
        config.issuer = base + "/";
        const FakeClock clock(TestIssuer::Now);
        QString error;
        NetworkFetcher untrusting({}, 5000);
        OidcVerifier strange(config, untrusting, clock);
        QVERIFY(!strange.refresh(&error));

        QList<QSslCertificate> authorities;
        QVERIFY(!loadAuthorities(dir.filePath("missing.crt"), &authorities, &error));
        QVERIFY2(error.contains("Can't read"), qPrintable(error));
        QVERIFY(!loadAuthorities(dir.filePath("issuer.key"), &authorities, &error));
        QVERIFY2(error.contains("no PEM certificates"), qPrintable(error));
        QVERIFY2(loadAuthorities(dir.filePath("issuer-ca.crt"), &authorities, &error), qPrintable(error));
        NetworkFetcher fetcher(authorities, 5000);
        OidcVerifier verifier(config, fetcher, clock);
        QVERIFY2(verifier.refresh(&error), qPrintable(error));
        QCOMPARE(verifier.keyCount(), std::size_t{1});
        QVERIFY(verifier.verify(rsa.token(TestIssuer::claims({{"iss", config.issuer}}))).valid);

        QVERIFY(!fetcher.get(QUrl(base + "/missing"), &error));
        QVERIFY2(error.contains("/missing"), qPrintable(error));
    }

    // On the key listener GET /v1/pools takes an OIDC token beside the keys;
    // no other route does, /metrics shows such a caller only the totals, and
    // a token not taken is answered 401 so the client gets a new one.
    void theHubTakesOidcTokensOnlyForPools() {
        TestIssuer issuer;
        OidcVerifier verifier(TestIssuer::config(), issuer.fetcher, issuer.clock);
        QString error;
        QVERIFY2(verifier.refresh(&error), qPrintable(error));
        const OidcAuthorizer readers(verifier);
        const QTemporaryDir dir;
        SqliteStore db(dir.filePath("hub.db"));
        SqliteHub keys(db);
        const QString key = newHubKey();
        QVERIFY(keys.addKey("laptop", hubKeyHash(key), 1));
        const KeyAuthorizer keyed(keys);
        FakeHub hub;
        hub.store.latest = {poolReading("main", "week", 40, 900)};
        HubMetrics metrics;
        HubServer server(hub.service, hub.reports, keyed, &metrics);
        server.serveMetrics();
        server.acceptPoolReaders(readers);
        HubListen where;
        where.port = 0;
        QVERIFY2(server.listen(where, &error), qPrintable(error));
        const quint16 port = server.port();
        const QByteArray jwt = "Bearer " + issuer.rsa.token(TestIssuer::claims());
        const QByteArray alk = "Bearer " + key.toLatin1();

        auto [status, body] = hubCall(port, "GET", "/v1/pools", jwt);
        QCOMPARE(status, QByteArray("HTTP/1.1 200 OK"));
        QCOMPARE(QJsonDocument::fromJson(body).object().value("pools").toArray().size(), 1);
        QCOMPARE(hubCall(port, "GET", "/v1/pools", alk).first, QByteArray("HTTP/1.1 200 OK"));
        QCOMPARE(hubCall(port, "GET", "/v1/pools", {}).first, QByteArray("HTTP/1.1 401 Unauthorized"));
        QCOMPARE(hubCall(port, "GET", "/v1/pools", "Bearer alk_nope").first, QByteArray("HTTP/1.1 401 Unauthorized"));
        for (const QJsonObject &changes :
             {QJsonObject{{"exp", TestIssuer::NowSeconds - 120}}, QJsonObject{{"aud", "elsewhere"}},
              QJsonObject{{"iss", "https://other.example/"}}, QJsonObject{{"nbf", TestIssuer::NowSeconds + 600}}}) {
            std::tie(status, body) =
                hubCall(port, "GET", "/v1/pools", "Bearer " + issuer.ec.token(TestIssuer::claims(changes)));
            QCOMPARE(status, QByteArray("HTTP/1.1 401 Unauthorized"));
        }
        std::tie(status, body) = hubCall(port, "GET", "/v1/pools", "Bearer not.a.token");
        QCOMPARE(status, QByteArray("HTTP/1.1 401 Unauthorized"));
        QVERIFY2(body.contains("isn't a JWT"), body.constData());

        // Every other route wants a key.
        QCOMPARE(hubCall(port, "GET", "/v1/status?provider=p&account=main", jwt).first,
                 QByteArray("HTTP/1.1 401 Unauthorized"));
        QCOMPARE(hubCall(port, "GET", "/v1/budget?provider=p&account=main", jwt).first,
                 QByteArray("HTTP/1.1 401 Unauthorized"));
        QCOMPARE(hubCall(port, "POST", "/v1/select", jwt, R"({"accounts": []})").first,
                 QByteArray("HTTP/1.1 401 Unauthorized"));
        QCOMPARE(hubCall(port, "POST", "/v1/ingest", jwt, R"({"machine": "vm"})").first,
                 QByteArray("HTTP/1.1 401 Unauthorized"));
        std::tie(status, body) = hubCall(port, "GET", "/metrics", jwt);
        QCOMPARE(status, QByteArray("HTTP/1.1 200 OK"));
        QVERIFY2(body.contains("\nallot_hub_pools "), body.constData());
        QVERIFY(!body.contains("allot_hub_pool_headroom_percent{"));
        QVERIFY(hubCall(port, "GET", "/metrics", alk).second.contains("allot_hub_pool_headroom_percent{"));

        // A token whose key may be among those being fetched: 503, ask again in a second.
        const TestSigner rotated("rsa-2", "RS256");
        const QByteArray fresh = "Bearer " + rotated.token(TestIssuer::claims());
        QCOMPARE(hubCall(port, "GET", "/v1/pools", fresh).first, QByteArray("HTTP/1.1 401 Unauthorized"));
        QByteArray busy;
        issuer.fetcher.during = [&] { busy = hubAnswer(port, "GET", "/v1/pools", fresh); };
        issuer.clock.set(TestIssuer::Now + OidcVerifier::Cooldown);
        QVERIFY2(verifier.refresh(&error), qPrintable(error));
        issuer.fetcher.during = nullptr;
        QVERIFY2(busy.startsWith("HTTP/1.1 503 Service Unavailable"), busy.constData());
        QVERIFY2(busy.toLower().contains("\r\nretry-after: 1\r\n"), busy.constData());

        // A listener not told to take tokens (the one for client certificates) doesn't.
        const Nobody nobody;
        HubServer agents(hub.service, hub.reports, nobody);
        QVERIFY2(agents.listen(where, &error), qPrintable(error));
        QCOMPARE(hubCall(agents.port(), "GET", "/v1/pools", jwt).first, QByteArray("HTTP/1.1 401 Unauthorized"));
    }

    // The hub keeps what is well-formed of a push, counts the rest, and keeps
    // nothing when the push has no machine or can't be stored.
    void theHubRefusesWhatIsMalformed() {
        FakeHubStore store;
        const FakeClock clock(1'000);
        HubService hub(store, clock);
        IngestBatch batch;
        batch.machine = "laptop";
        batch.messages = {{"p", Message{"msg_1", 10, "allot", {}, {}, {}, {}}, "main"},
                          {"p", Message{"", 10, "allot", {}, {}, {}, {}}, "main"}};
        batch.readings = {poolReading("main", "week", 40, 10), poolReading("main", "week", -5, 10)};
        bool stored = false;
        IngestCount count = hub.ingest(batch, &stored);
        QVERIFY(stored);
        QCOMPARE(count.messages, 1);
        QCOMPARE(count.readings, 1);
        QCOMPARE(count.refused, 2);
        QCOMPARE(store.batches.size(), std::size_t{1});
        QCOMPARE(store.batches[0].readings.size(), std::size_t{1});
        // Sent again, what is well-formed is already there: no new rows.
        count = hub.ingest(batch, &stored);
        QVERIFY(stored);
        QCOMPARE(count.messages, 0);
        QCOMPARE(count.readings, 0);
        QCOMPARE(count.duplicates, 2);
        QCOMPARE(count.refused, 2);

        batch.machine.clear();
        count = hub.ingest(batch, &stored);
        QVERIFY(!stored);
        QCOMPARE(count.refused, 4);
        batch.machine = "laptop";
        store.failing = true;
        count = hub.ingest(batch, &stored);
        QVERIFY(!stored);
        QCOMPARE(count.messages, 0);
    }

    // The hub's store takes a push twice as once, keeps each key's hash and
    // not the key, and finds each account's latest reading of each window.
    void theHubStoreIsIdempotent() {
        const QTemporaryDir dir;
        SqliteStore db(dir.filePath("hub.db"));
        SqliteHub hub(db);
        IngestBatch batch;
        batch.machine = "vm-1";
        batch.messages = {{"p", Message{"msg_1", 10, "allot", std::string("s1"), {}, {}, {}}, "main"}};
        batch.readings = {poolReading("main", "week", 40, 10), poolReading("main", "week", 50, 20),
                          poolReading("work", "week", 60, 21)};
        const std::optional<IngestWritten> first = hub.ingest(batch, 100);
        QVERIFY(first && first->messages == 1 && first->readings == 3);
        const std::optional<IngestWritten> again = hub.ingest(batch, 200);
        QVERIFY(again && again->messages == 0 && again->readings == 0);
        QCOMPARE(db.messages("p", 0).size(), std::size_t{1});
        QCOMPARE(hub.sessionAccounts("p").size(), std::size_t{1});
        QCOMPARE(hub.machines().at("vm-1"), std::int64_t{200});
        std::vector<Reading> latest = hub.latestReadings();
        std::sort(latest.begin(), latest.end(),
                  [](const Reading &a, const Reading &b) { return a.account < b.account; });
        QCOMPARE(latest.size(), std::size_t{2});
        QCOMPARE(latest[0].percent, 50.0);
        QCOMPARE(latest[1].percent, 60.0);

        const QString key = newHubKey();
        QVERIFY(key.startsWith("alk_"));
        QVERIFY(hub.addKey("laptop", hubKeyHash(key), 1));
        QVERIFY(!hub.addKey("laptop", hubKeyHash(newHubKey()), 1));
        QCOMPARE(hub.keyNamed(hubKeyHash(key)).value_or(QString()), QString("laptop"));
        QVERIFY(!hub.keyNamed(key).has_value());
        QVERIFY(hub.revokeKey("laptop", 2));
        QVERIFY(!hub.keyNamed(hubKeyHash(key)).has_value());
        QVERIFY(!hub.revokeKey("laptop", 3));

        QVERIFY(hub.setAccountAlias("main", "personal"));
        QCOMPARE(hub.accountAliases().at("main"), std::string("personal"));
        QVERIFY(hub.setAccountAlias("main", ""));
        QVERIFY(hub.accountAliases().empty());
    }

    // Two machines that read a window in the same millisecond each keep their
    // reading, and the higher one is the pool's level.
    void theHubKeepsEachMachinesReadings() {
        const QTemporaryDir dir;
        SqliteStore db(dir.filePath("hub.db"));
        SqliteHub hub(db);
        IngestBatch laptop;
        laptop.machine = "laptop";
        laptop.readings = {poolReading("main", "week", 40, 10)};
        IngestBatch vm;
        vm.machine = "vm-1";
        vm.readings = {poolReading("main", "week", 41, 10)};
        QVERIFY(hub.ingest(laptop, 100) && hub.ingest(vm, 100) && hub.ingest(laptop, 200));
        ReadingQuery query;
        query.provider = "p";
        query.window = "week";
        QCOMPARE(db.readings(query).size(), std::size_t{2});
        const std::vector<Pool> pools = poolsOf(hub.latestReadings(), {}, 10, 1000);
        QCOMPARE(pools.size(), std::size_t{1});
        QCOMPARE(pools.front().headroom, 59.0);
    }

    // A session that goes from one account to another and back is counted
    // under each for its own responses: within a push, over several, in
    // whatever order they arrive, and after a resend.
    void aSessionCanReturnToAnAccount() {
        const auto answered = [](const char *id, std::int64_t ts, const char *account) {
            return PushedMessage{"p", Message{id, ts, "allot", std::string("s1"), {}, {}, {}}, account};
        };
        const auto spans = [](const SqliteHub &hub) {
            std::vector<std::pair<std::string, std::int64_t>> found;
            for (const SessionAccount &s : hub.sessionAccounts("p"))
                found.emplace_back(s.account, s.since);
            return found;
        };
        const std::vector<std::pair<std::string, std::int64_t>> expected{{"a", 10}, {"b", 30}, {"a", 40}};
        IngestBatch whole;
        whole.machine = "laptop";
        whole.messages = {answered("m1", 10, "a"), answered("m2", 20, "a"), answered("m3", 30, "b"),
                          answered("m4", 40, "a")};

        const QTemporaryDir dir;
        SqliteStore one(dir.filePath("one.db"));
        SqliteHub atOnce(one);
        QVERIFY(atOnce.ingest(whole, 100));
        QVERIFY(spans(atOnce) == expected);
        QVERIFY(atOnce.ingest(whole, 200));
        QVERIFY(spans(atOnce) == expected);

        // The session's ends arrive first, and its middle later.
        SqliteStore two(dir.filePath("two.db"));
        SqliteHub inParts(two);
        IngestBatch ends = whole;
        ends.messages = {whole.messages[0], whole.messages[3]};
        IngestBatch middle = whole;
        middle.messages = {whole.messages[1], whole.messages[2]};
        QVERIFY(inParts.ingest(ends, 100) && inParts.ingest(middle, 200) && inParts.ingest(ends, 300));
        QVERIFY(spans(inParts) == expected);

        // An account that wasn't known is filled in by a resend, which drops
        // the shares worked out without it; a known one stays.
        IngestBatch unknown = whole;
        unknown.messages = {answered("m5", 50, "")};
        QVERIFY(inParts.ingest(unknown, 400));
        QVERIFY(inParts.ingest(unknown, 450));
        QVERIFY(spans(inParts) == expected);
        const std::int64_t shares = two.shareGeneration("p");
        unknown.messages = {answered("m5", 50, "b"), answered("m1", 10, "b")};
        QVERIFY(inParts.ingest(unknown, 500));
        QCOMPARE(two.shareGeneration("p"), shares + 1);
        QVERIFY(inParts.ingest(unknown, 600));
        QCOMPARE(two.shareGeneration("p"), shares + 1);
        auto filled = expected;
        filled.emplace_back("b", 50);
        QVERIFY(spans(inParts) == filled);
        QCOMPARE(two.messages("p", 0).size(), std::size_t{5});
    }

    // Two accounts one machine read in the same millisecond each keep their
    // reading, and both are in the pools; a resend of either is a duplicate,
    // neither stored again nor refused.
    void aMachinesTwoAccountsReadAtOnceEachKeepTheirs() {
        const QTemporaryDir dir;
        SqliteStore db(dir.filePath("hub.db"));
        SqliteHub store(db);
        const FakeClock clock(1'000);
        HubService hub(store, clock);
        IngestBatch batch;
        batch.machine = "laptop";
        batch.messages = {{"p", Message{"msg_1", 10, "allot", std::string("s1"), {}, {}, {}}, "personal"}};
        batch.readings = {poolReading("personal", "week", 40, 10), poolReading("work", "week", 70, 10)};
        bool stored = false;
        IngestCount count = hub.ingest(batch, &stored);
        QVERIFY(stored);
        QCOMPARE(count.messages, 1);
        QCOMPARE(count.readings, 2);
        QCOMPARE(count.duplicates, 0);
        QCOMPARE(count.refused, 0);
        std::vector<Reading> latest = store.latestReadings();
        std::sort(latest.begin(), latest.end(),
                  [](const Reading &a, const Reading &b) { return a.account < b.account; });
        QCOMPARE(latest.size(), std::size_t{2});
        QCOMPARE(latest[0].account, std::string("personal"));
        QCOMPARE(latest[0].percent, 40.0);
        QCOMPARE(latest[1].account, std::string("work"));
        QCOMPARE(latest[1].percent, 70.0);

        count = hub.ingest(batch, &stored);
        QVERIFY(stored);
        QCOMPARE(count.messages, 0);
        QCOMPARE(count.readings, 0);
        QCOMPARE(count.duplicates, 3);
        QCOMPARE(count.refused, 0);
    }

    // A reading that doesn't name its account is still taken once, however
    // often it is sent, and stays out of the pools.
    void anAccountlessReadingIsTakenOnceAndPoolsNothing() {
        const QTemporaryDir dir;
        SqliteStore db(dir.filePath("hub.db"));
        SqliteHub store(db);
        const FakeClock clock(1'000);
        HubService hub(store, clock);
        IngestBatch batch;
        batch.machine = "laptop";
        batch.readings = {poolReading("", "week", 40, 10)};
        bool stored = false;
        IngestCount count = hub.ingest(batch, &stored);
        QVERIFY(stored);
        QCOMPARE(count.readings, 1);
        count = hub.ingest(batch, &stored);
        QVERIFY(stored);
        QCOMPARE(count.readings, 0);
        QCOMPARE(count.duplicates, 1);
        QVERIFY(store.latestReadings().empty());
        QSqlQuery q(db.db());
        QVERIFY(q.exec("SELECT COUNT(*), MIN(account IS NOT NULL) FROM readings") && q.next());
        QCOMPARE(q.value(0).toInt(), 1);
        QCOMPARE(q.value(1).toInt(), 1);
    }

    // `retry` is the retry_after as JSON; none when empty.
    static std::string limitLine(const std::string &time, const std::string &account, const std::string &retry = {}) {
        QJsonObject line{{"time", toQt(time)},       {"session_id", "s1"}, {"provider", "openai-chatgpt"},
                         {"account", toQt(account)}, {"model", "example"}, {"error_code", "usage_limit_reached"}};
        if (!retry.empty())
            line.insert("retry_after",
                        QJsonDocument::fromJson(QByteArray::fromStdString("[" + retry + "]")).array().at(0));
        return QJsonDocument(line).toJson(QJsonDocument::Compact).toStdString() + "\n";
    }

    // Adjutant's limit ledger: every month of it, whole lines only, each line
    // once, and what isn't a ChatGPT limit is passed over. None is a response.
    void chatgptLimitsAreReadOnce() {
        const QTemporaryDir dir;
        const std::string state = toStd(dir.path());
        const std::string last = limitLine("2027-01-02T00:00:00Z", "demo");
        const QString december = dir.filePath("limits/2026-12.jsonl");
        const QString january = dir.filePath("limits/2027-01.jsonl");
        const std::string first = "not json\n[]\n" + limitLine("2026-12-31T23:50:00Z", "demo", "\"90\"")
                                  + limitLine("2026-12-31T23:51:00Z", "demo", "60")
                                  + limitLine("2026-12-31T23:52:00Z", "demo", "\"Fri, 01 Jan 2027 00:10:00 GMT\"")
                                  + limitLine("2026-12-31T23:53:00Z", "demo", "\"soon\"")
                                  + limitLine("2026-12-31T23:54:00Z", "demo", "-5") + limitLine("no time", "demo")
                                  + limitLine("2026-12-31T23:55:00Z", "")
                                  + R"({"time":"2026-12-31T23:56:00Z","provider":"openai","account":"demo",)"
                                    R"("error_code":"x"})"
                                    "\n"
                                  + R"({"time":"2026-12-31T23:56:00Z","provider":"openai-chatgpt","account":"demo"})"
                                    "\n";
        write(december, QByteArray::fromStdString(first));
        write(january, QByteArray::fromStdString(limitLine("2027-01-01T00:00:00Z", "other") + last.substr(0, 40)));
        write(dir.filePath("limits/2026-13.jsonl"), QByteArray::fromStdString(last));

        UsageCursor cursor;
        std::vector<LimitEvent> found;
        std::size_t messages = 0;
        const BatchSink sink = [&found, &messages](const ScanBatch &batch) {
            found.insert(found.end(), batch.limits.begin(), batch.limits.end());
            messages += batch.messages.size();
            return 0;
        };
        // Only whoever asks for the limits gets them.
        UsageCursor plain;
        ChatGPTScanner(state, "shop", "", "").scanAll(plain, sink);
        QVERIFY(found.empty() && plain.positions.empty());

        using Reads = ChatGPTScanner::Reads;
        ChatGPTScanner scanner(state, "shop", "", "", Reads::UsageAndLimits);
        scanner.scanAll(cursor, sink);
        QCOMPARE(found.size(), std::size_t{6});
        QCOMPARE(messages, std::size_t{0});
        const std::int64_t hit = Plain::parseIsoTime("2026-12-31T23:50:00Z");
        QCOMPARE(found[0].ts, hit);
        QCOMPARE(found[0].account, std::string("demo"));
        QCOMPARE(found[0].session, std::string("s1"));
        QCOMPARE(found[0].model, std::string("example"));
        QCOMPARE(found[0].code, std::string("usage_limit_reached"));
        QCOMPARE(found[0].retryAt, hit + 90'000);
        QCOMPARE(found[1].retryAt, found[1].ts + 60'000);
        QCOMPARE(found[2].retryAt, Plain::parseIsoTime("2027-01-01T00:10:00Z"));
        QCOMPARE(found[3].retryAt, std::int64_t{0});
        QCOMPARE(found[4].retryAt, std::int64_t{0});
        QCOMPARE(found[5].account, std::string("other"));

        // The line that was being written is read once it is whole, and only then.
        scanner.scanAll(cursor, sink);
        QCOMPARE(found.size(), std::size_t{6});
        write(january, QByteArray::fromStdString(limitLine("2027-01-01T00:00:00Z", "other") + last));
        scanner.scanAll(cursor, sink);
        scanner.scanAll(cursor, sink);
        QCOMPARE(found.size(), std::size_t{7});
        QCOMPARE(found[6].ts, Plain::parseIsoTime("2027-01-02T00:00:00Z"));

        // A told account overrides the ledger's.
        UsageCursor again;
        found.clear();
        ChatGPTScanner(state, "shop", "", "told", Reads::UsageAndLimits).scanAll(again, sink);
        QCOMPARE(found.size(), std::size_t{8});
        QVERIFY(std::all_of(found.begin(), found.end(), [](const LimitEvent &l) { return l.account == "told"; }));

        for (const char *text : {"", "Fri, 01 Jan 2027 00:10:00 UTC", "Fri, 01 Foo 2027 00:10:00 GMT",
                                 "Fri, 41 Jan 2027 00:10:00 GMT", "2027-01-01T00:10:00Z"})
            QVERIFY2(Plain::parseHttpDate(text) == 0, text);
        QCOMPARE(Plain::parseHttpDate("Sun, 06 Nov 1994 08:49:37 GMT"), std::int64_t{784111777000});
    }

    // The plan's reset time, where a line has one: the time itself first, then
    // the seconds after the limit. An invalid one is as good as none.
    void chatgptLimitsKnowThePlanReset() {
        const std::int64_t hit = Plain::parseIsoTime("2027-01-01T00:00:00Z");
        const std::vector<std::pair<std::string, std::int64_t>> cases{
            {"", 0},
            {R"("resets_at":"2027-01-01T02:00:00Z")", hit + (2 * Hour)},
            {R"("resets_in_seconds":3600)", hit + Hour},
            {R"("resets_at":"2027-01-01T02:00:00Z","resets_in_seconds":3600)", hit + (2 * Hour)},
            {R"("resets_at":"soon","resets_in_seconds":3600)", hit + Hour},
            {R"("resets_at":"2026-12-31T23:00:00Z","resets_in_seconds":3600)", hit + Hour},  // before the limit
            {R"("resets_at":"2027-01-01T02:00:00Z","resets_in_seconds":"x")", hit + (2 * Hour)},
            {R"("resets_at":"2027-01-01T02:00:00")", 0},  // no zone
            {R"("resets_at":1798768800)", 0},
            {R"("resets_at":null,"resets_in_seconds":null)", 0},
            {R"("resets_in_seconds":"3600")", 0},
            {R"("resets_in_seconds":1.5)", 0},
            {R"("resets_in_seconds":0)", 0},
            {R"("resets_in_seconds":-1)", 0},
            {R"("resets_in_seconds":1e300)", 0},
            {R"("resets_in_seconds":253402300800)", 0}};
        std::string ledger;
        for (const auto &[fields, resetsAt] : cases)
            ledger += R"({"time":"2027-01-01T00:00:00Z","provider":"openai-chatgpt","account":"demo",)"
                      R"("error_code":"x","retry_after":"60")"
                      + (fields.empty() ? "" : "," + fields) + "}\n";
        const QTemporaryDir dir;
        write(dir.filePath("limits/2027-01.jsonl"), QByteArray::fromStdString(ledger));
        UsageCursor cursor;
        std::vector<LimitEvent> found;
        ChatGPTScanner(toStd(dir.path()), "shop", "", "", ChatGPTScanner::Reads::UsageAndLimits)
            .scanAll(cursor, [&found](const ScanBatch &batch) {
                found.insert(found.end(), batch.limits.begin(), batch.limits.end());
                return 0;
            });
        QCOMPARE(found.size(), cases.size());
        for (std::size_t i = 0; i < cases.size(); ++i) {
            QVERIFY2(found[i].resetsAt == cases[i].second, cases[i].first.c_str());
            QCOMPARE(found[i].retryAt, hit + Minute);  // the request's hint is its own
        }
    }

    // Each line of a ledger says which run it is of, or doesn't; no line speaks
    // for another, and one that is passed over leaves the rest in step.
    void chatgptLinesSayWhichRunTheyAreOf() {
        const auto usage = [](const std::string &id, const std::string &more) {
            return R"({"time":"2027-01-01T00:00:00Z","provider":"openai-chatgpt","account":"demo","output_tokens":1,)"
                   R"("response_id":)"
                   + Plain::jsonString(id) + more + "}\n";
        };
        const std::string all = R"(,"agent_id":"agt_1","runtime":"adjutant-native","flow_team_id":"tm_1",)"
                                R"("flow_project_id":"prj_1","flow_instance_id":"ins_1","flow_work_item_id":"wi_1",)"
                                R"("flow_worker_run_id":"run_1","turn_id":"turn_1")";
        const QTemporaryDir dir;
        write(dir.filePath("usage/2027-01.jsonl"),
              QByteArray::fromStdString(usage("old", "") + usage("full", all) + usage("", all)
                                        + usage("part", R"(,"agent_id":"","runtime":7,"flow_worker_run_id":"run_2")")));
        write(dir.filePath("limits/2027-01.jsonl"),
              QByteArray::fromStdString(R"({"time":"2027-01-01T00:00:00Z","provider":"openai-chatgpt",)"
                                        R"("account":"demo","error_code":"x")"
                                        + all + "}\n" + limitLine("2027-01-01T00:00:01Z", "demo")));
        std::vector<Message> messages;
        std::vector<UsageAttribution> attributions;
        std::vector<LimitEvent> limits;
        UsageCursor cursor;
        ChatGPTScanner(toStd(dir.path()), "shop", "", "", ChatGPTScanner::Reads::UsageAndLimits)
            .scanAll(cursor, [&](const ScanBatch &batch) {
                messages.insert(messages.end(), batch.messages.begin(), batch.messages.end());
                attributions.insert(attributions.end(), batch.attributions.begin(), batch.attributions.end());
                limits.insert(limits.end(), batch.limits.begin(), batch.limits.end());
                return 0;
            });
        QCOMPARE(messages.size(), std::size_t{3});
        QCOMPARE(attributions.size(), std::size_t{3});
        QVERIFY(attributions[0].empty());
        QCOMPARE(messages[1].id, std::string("full"));
        for (const UsageAttribution &said : {attributions[1], limits.at(0).attribution}) {
            QCOMPARE(said.agentId, std::string("agt_1"));
            QCOMPARE(said.runtime, std::string("adjutant-native"));
            QCOMPARE(said.flowTeamId, std::string("tm_1"));
            QCOMPARE(said.flowProjectId, std::string("prj_1"));
            QCOMPARE(said.flowInstanceId, std::string("ins_1"));
            QCOMPARE(said.flowWorkItemId, std::string("wi_1"));
            QCOMPARE(said.flowWorkerRunId, std::string("run_1"));
            QCOMPARE(said.turnId, std::string("turn_1"));
        }
        QCOMPARE(messages[2].id, std::string("part"));
        QCOMPARE(attributions[2].flowWorkerRunId, std::string("run_2"));
        QVERIFY(attributions[2].agentId.empty() && attributions[2].runtime.empty());
        QVERIFY(limits.at(1).attribution.empty());
    }

    static PushedMessage tokenMessage(const std::string &id, const std::string &account, std::int64_t ts,
                                      std::int64_t output) {
        Message message;
        message.id = id;
        message.ts = ts;
        message.project = "shop";
        message.tokens.output = output;
        return {ChatGPTScanner::ProviderId, message, account};
    }

    // An account without percentages is a pool all the same: its headroom is
    // unknown until it hits a limit, 0 until the limit ends, and while it is
    // limited no work is sent there, whatever its priority.
    void aTokenAccountIsAPoolAndIsHeldAtItsLimit() {
        const std::string provider = ChatGPTScanner::ProviderId;
        const std::int64_t now = 1'800'000'000'000;
        const QTemporaryDir dir;
        SqliteStore db(dir.filePath("hub.db"));
        SqliteHub store(db);
        const FakeClock clock(now);
        HubService hub(store, clock, {}, provider);
        FakeFitCache cache;
        const FakeBudgetStore budgets;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const FleetReports fleet({}, {store, store, cache, budgets}, names, clock, provider);
        const auto push = [&hub](const IngestBatch &batch) {
            bool stored = false;
            const IngestCount count = hub.ingest(batch, &stored);
            return stored ? count : IngestCount{-1, -1, -1, -1, -1};
        };
        const auto pool = [&hub](const std::string &id) {
            for (const Pool &p : hub.pools().pools)
                if (p.id == id)
                    return p;
            return Pool();
        };
        const std::string id = provider + "-demo";
        const FleetReports::BudgetQuestion ask{provider, "demo", "shop", Priority::Critical, ""};

        IngestBatch used;
        used.machine = "vm";
        used.messages = {tokenMessage("a", "demo", now - Hour, 10), tokenMessage("b", "demo", now - (2 * Day), 200),
                         tokenMessage("c", "demo", now - (8 * Day), 3000), tokenMessage("d", "spare", now - Hour, 1)};
        QCOMPARE(push(used).messages, 4);
        Pool demo = pool(id);
        QCOMPARE(demo.windows.size(), std::size_t{2});
        QCOMPARE(demo.windows[0].tokens.value_or(-1), std::int64_t{10});
        QCOMPARE(demo.windows[1].tokens.value_or(-1), std::int64_t{210});
        QVERIFY(!demo.limited && !demo.headroomKnown());
        // Not known is null, never 0, and nothing to recommend.
        QJsonObject json = poolsJson(hub.pools()).value("pools").toArray().at(0).toObject();
        QCOMPARE(json.value("limited"), QJsonValue(false));
        for (const char *field : {"headroom", "limitedAt", "retryAt"})
            QVERIFY2(json.contains(field) && json.value(field).isNull(), field);
        const QJsonObject window = json.value("windows").toArray().at(0).toObject();
        for (const char *field : {"percent", "remaining", "resetsAt"})
            QVERIFY2(window.contains(field) && window.value(field).isNull(), field);
        QCOMPARE(window.value("tokens").toInteger(), qint64{10});
        QCOMPARE(hub.pools().recommended, std::string());
        QVERIFY(fleet.budget(ask).decision.allow);
        QVERIFY(!HubMetrics().text(hub.pools(), true, true).contains("allot_hub_pool_headroom_percent{"));

        // A limit without a time to try again. Pushed twice, it is one.
        IngestBatch refused;
        refused.machine = "vm";
        refused.limits = {{provider, "demo", now - Minute, 0, "s1", "example", "usage_limit_reached"},
                          {provider, "", now - Minute, 0, "s1", "example", "usage_limit_reached"}};
        IngestCount count = push(refused);
        QCOMPARE(count.limits, 1);
        QCOMPARE(count.refused, 1);
        count = push(refused);
        QCOMPARE(count.limits, 0);
        QCOMPARE(count.duplicates, 1);
        demo = pool(id);
        QVERIFY(demo.limited && demo.headroomKnown() && demo.fresh);
        QCOMPARE(demo.headroom, 0.0);
        QCOMPARE(demo.limitedAt, now - Minute);
        QCOMPARE(demo.retryAt, now - Minute + (5 * Hour));
        // It is no response: the tokens are as they were.
        QCOMPARE(demo.windows[1].tokens.value_or(-1), std::int64_t{210});
        json = poolsJson(hub.pools()).value("pools").toArray().at(0).toObject();
        QCOMPARE(json.value("limited"), QJsonValue(true));
        QCOMPARE(json.value("headroom"), QJsonValue(0.0));
        QCOMPARE(json.value("limitedAt").toInteger(), now - Minute);
        QCOMPARE(json.value("retryAt").toInteger(), now - Minute + (5 * Hour));
        const QByteArrayList lines = HubMetrics().text(hub.pools(), true, true).split('\n');
        const QByteArray labels = R"({pool="openai-chatgpt-demo",provider="openai-chatgpt",account="demo"} )";
        QVERIFY(lines.contains("allot_hub_pool_headroom_percent" + labels + "0"));
        QVERIFY(lines.contains("allot_hub_pool_limited" + labels + "1"));
        QVERIFY(lines.contains(
            R"(allot_hub_pool_limited{pool="openai-chatgpt-spare",provider="openai-chatgpt",account="spare"} 0)"));

        QVERIFY(!fleet.budget(ask).decision.allow);
        QVERIFY(fleet.budget({provider, "nobody", "", Priority::Normal, ""}).problem
                == FleetReports::Problem::NoSuchAccount);
        FleetReports::SelectQuestion question;
        question.priority = Priority::Critical;
        question.options.strategy = SelectStrategy::Sequential;
        question.candidates = {{"demo", provider, "demo", "", CandidateTier::Subscription},
                               {"spare", provider, "spare", "", CandidateTier::Subscription}};
        const FleetReports::SelectAnswer answer = fleet.select(question);
        QVERIFY((rankedIds(answer.ranked) == std::vector<std::string>{"spare", "demo"}));
        QVERIFY(answer.selection.allow);
        question.candidates.pop_back();
        QVERIFY(!fleet.select(question).selection.allow);
        const std::optional<Pool> shown = fleet.status(provider, "demo").pool;
        QVERIFY(shown && shown->limited);

        // It stands until the account is answered again.
        used.messages = {tokenMessage("e", "demo", now - Minute, 1)};
        QCOMPARE(push(used).messages, 1);
        QVERIFY(pool(id).limited);  // a response of the same moment isn't after it
        used.messages = {tokenMessage("f", "demo", now, 1)};
        QCOMPARE(push(used).messages, 1);
        QVERIFY(!pool(id).limited);
        QCOMPARE(pool(id).limitedAt, std::int64_t{0});
        QVERIFY(fleet.budget(ask).decision.allow);

        // An account that was only ever refused is a pool too, by its fleet name.
        QVERIFY(store.setAccountAlias("local", "fleet"));
        refused.limits = {{provider, "local", clock.now(), 0, "s3", "example", "usage_limit_reached"}};
        QVERIFY(store.ingest(refused, clock.now()).has_value());
        QVERIFY(pool(provider + "-fleet").limited);
        QVERIFY(fleet.status(provider, "fleet").report.has_value());
    }

    // With a cap, an account's headroom is estimated from its tokens; a limit
    // still leaves nothing, and an estimate is never what work is routed by.
    void aTokenCapEstimatesTheHeadroom() {
        const std::string provider = ChatGPTScanner::ProviderId;
        const std::int64_t now = 1'800'000'000'000;
        FakeHubStore store;
        const FakeClock clock(now);
        const HubService hub(store, clock, {}, provider);
        store.uses = {{"local", 450, 600, now}, {"spare", 5, 5, now}};
        store.aliases = {{"local", "demo"}};
        const auto demo = [&hub] { return hub.pools().pools.at(0); };
        const auto json = [&hub] { return poolsJson(hub.pools()).value("pools").toArray().at(0).toObject(); };
        const auto window = [&json](int i) { return json().value("windows").toArray().at(i).toObject(); };

        // Without a cap, or with another account's, nothing is estimated.
        store.caps = {{"local", {1000, 1000}}, {"nobody", {1, 1}}};
        QCOMPARE(hub.pools().pools.size(), std::size_t{2});
        QVERIFY(!demo().headroomKnown() && !demo().estimated);
        QCOMPARE(window(0).value("estimated"), QJsonValue(false));
        QVERIFY(window(0).value("percent").isNull());

        // The tighter of the two windows is the headroom.
        store.caps = {{"demo", {500, 6000}}};
        QVERIFY(demo().estimated && demo().headroomKnown() && !demo().limited);
        QCOMPARE(demo().headroom, 10.0);
        QCOMPARE(demo().tightest, provider + ".5h");
        QCOMPARE(window(0).value("percent"), QJsonValue(90.0));
        QCOMPARE(window(0).value("remaining"), QJsonValue(10.0));
        QCOMPARE(window(0).value("tokens").toInteger(), qint64{450});
        QCOMPARE(window(0).value("estimated"), QJsonValue(true));
        QCOMPARE(window(1).value("percent"), QJsonValue(10.0));
        QCOMPARE(json().value("headroom"), QJsonValue(10.0));
        const QByteArray sample = "allot_hub_pool_headroom_percent"
                                  R"({pool="openai-chatgpt-demo",provider="openai-chatgpt",account="demo"} )";
        QVERIFY(HubMetrics().text(hub.pools(), true, true).split('\n').contains(sample + "10"));
        QCOMPARE(hub.pools().recommended, std::string());

        // A cap on one window leaves the other unknown; past the cap is 100%.
        store.caps = {{"demo", {0, 300}}};
        QVERIFY(window(0).value("percent").isNull());
        QCOMPARE(window(1).value("percent"), QJsonValue(100.0));
        QCOMPARE(demo().tightest, provider + ".7d");
        QCOMPARE(demo().headroom, 0.0);
        QVERIFY(!demo().limited);

        // A limit is 0 whatever the estimate says, until it ends.
        store.caps = {{"demo", {1000000, 1000000}}};
        QVERIFY(demo().headroom > 99.0);
        store.hits = {{provider, "local", now, 0, "s", "m", "c"}};
        QVERIFY(demo().limited && !demo().estimated);
        QCOMPARE(demo().headroom, 0.0);
        QVERIFY(HubMetrics().text(hub.pools(), true, true).split('\n').contains(sample + "0"));
        store.uses[0].lastAt = now + 1;
        QVERIFY(!demo().limited && demo().headroom > 99.0);
    }

    void aTokenCapFileIsChecked() {
        QString error;
        const QString provider = QStringLiteral("openai-chatgpt");
        const auto read = parseTokenCaps(R"({
            // from allot hub calibrate
            "openai-chatgpt": [
                {"account": "demo", "windows": {"5h": 2000, "7d": 30000}},
                {"account": "spare", "windows": {"7d": 9007199254740993}},
            ],
        })",
                                         provider, &error);
        QVERIFY2(read.has_value(), qPrintable(error));
        const std::map<std::string, TokenCap> caps = read.value_or(std::map<std::string, TokenCap>());
        QCOMPARE(caps.size(), std::size_t{2});
        QCOMPARE(caps.at("demo").inShort, std::int64_t{2000});
        QCOMPARE(caps.at("demo").inLong, std::int64_t{30000});
        QCOMPARE(caps.at("spare").inShort, std::int64_t{0});
        QCOMPARE(caps.at("spare").inLong, std::int64_t{9007199254740993});
        const auto none = parseTokenCaps(R"({"openai-chatgpt": []})", provider, &error);
        QVERIFY(none && none->empty());

        for (const char *entry :
             {"1", R"({"account": "a"})", R"({"account": " ", "windows": {"5h": 1}})", R"({"windows": {"5h": 1}})",
              R"({"account": "a", "windows": {}})", R"({"account": "a", "windows": {"1h": 1}})",
              R"({"account": "a", "windows": {"5h": 0}})", R"({"account": "a", "windows": {"5h": -1}})",
              R"({"account": "a", "windows": {"5h": 1.5}})", R"({"account": "a", "windows": {"5h": "1"}})",
              R"({"account": "a", "windows": {"5h": null}})", R"({"account": "a", "windows": {"5h": 1}, "x": 1})",
              R"({"account": "a", "windows": {"5h": 1}}, {"account": "a", "windows": {"7d": 1}})"}) {
            error.clear();
            QVERIFY2(!parseTokenCaps(QByteArray(R"({"openai-chatgpt": [)") + entry + "]}", provider, &error), entry);
            QVERIFY2(error.startsWith("openai-chatgpt["), qPrintable(error));
        }
        for (const char *text :
             {"", "[]", "{}", "{", R"({"openai-chatgpt": {}})", R"({"openai-chatgpt": [], "claude": []})"}) {
            error.clear();
            QVERIFY2(!parseTokenCaps(text, provider, &error), text);
            QVERIFY2(!error.isEmpty(), text);
        }
        const QByteArray empty = R"({"openai-chatgpt": []})";
        QVERIFY(!parseTokenCaps(empty + QByteArray(MaxPolicyBytes, ' '), provider, &error));
    }

    // What an account had used at each limit, over all its machines' names for
    // it: what came after a limit, or as another account, isn't in it.
    void calibratingAddsUpTheTokensBeforeEachLimit() {
        const std::string provider = ChatGPTScanner::ProviderId;
        const std::int64_t now = 1'800'000'000'000;
        const QTemporaryDir dir;
        SqliteStore db(dir.filePath("hub.db"));
        SqliteHub store(db);
        const FakeClock clock(now);
        const HubService hub(store, clock, {}, provider);
        const std::int64_t first = now - (3 * Day);
        const std::int64_t second = now - Hour;
        IngestBatch batch;
        batch.machine = "vm";
        batch.messages = {tokenMessage("a", "demo", first - (8 * Day), 100000),
                          tokenMessage("b", "demo", first - Day, 1000),
                          tokenMessage("c", "demo", first - (5 * Hour), 200),  // just out of the short window
                          tokenMessage("d", "local", first, 30),
                          tokenMessage("e", "demo", first + 1, 4),
                          tokenMessage("f", "spare", first - 1, 7),
                          tokenMessage("g", "demo", second - Minute, 50)};
        const auto limit = [&provider](const std::string &account, std::int64_t ts, const char *session) {
            return LimitEvent{provider, account, ts, 0, session, "m", "c"};
        };
        batch.limits = {limit("demo", second, "s1"), limit("local", first, "s1"), limit("demo", first, "s2")};
        QVERIFY(store.ingest(batch, now).has_value());
        QVERIFY(store.setAccountAlias("local", "demo"));

        const auto answer = hub.calibrate("demo");
        QVERIFY(answer.has_value());
        const std::vector<LimitUse> uses = answer.value_or(std::vector<LimitUse>());
        QCOMPARE(uses.size(), std::size_t{2});
        QCOMPARE(uses.at(0).at, first);
        QCOMPARE(uses.at(0).inShort, std::int64_t{30});
        QCOMPARE(uses.at(0).inLong, std::int64_t{1230});
        QCOMPARE(uses.at(1).at, second);
        QCOMPARE(uses.at(1).inShort, std::int64_t{50});
        QCOMPARE(uses.at(1).inLong, std::int64_t{1284});
        // One without a limit has nothing to suggest; one nobody used isn't there.
        const auto spare = hub.calibrate("spare");
        QVERIFY(spare.has_value() && spare->empty());
        QVERIFY(!hub.calibrate("nobody").has_value());

        // The caps are kept as they were written, and used at once.
        QVERIFY(store.setTokenCaps(R"({"openai-chatgpt": [{"account": "demo", "windows": {"5h": 100}}]})"));
        QCOMPARE(store.tokenCaps(provider).at("demo").inShort, std::int64_t{100});
        QVERIFY(store.tokenCaps("other").empty());
        QVERIFY(store.setTokenCaps("damaged"));
        QVERIFY(store.tokenCaps(provider).empty());
    }

    // Every limit ends by itself: 5 hours after it was hit, or at the time the
    // provider gave when that is later. A new one starts the hold again.
    void aLimitEndsByItself() {
        const std::int64_t now = 1'800'000'000'000;
        FakeClock clock(now);
        const auto at = [&clock](std::vector<LimitEvent> limits) {
            return tokenPoolsOf({"p", {{"a", 0, 0, 1}}, std::move(limits), {}}, {}, clock.now(), Hour).at(0);
        };
        const auto hit = [](std::int64_t ts, std::int64_t retryAt) {
            return LimitEvent{"p", "a", ts, retryAt, "s", "m", "c"};
        };
        const std::vector<std::pair<std::int64_t, std::int64_t>> holds{
            {0, 5 * Hour},                  // not said
            {now + Minute, 5 * Hour},       // sooner than the hold: only a floor
            {now + (7 * Hour), 7 * Hour}};  // later: it wins
        for (const auto &[retryAt, length] : holds) {
            clock.set(now + length - 1);
            QVERIFY(at({hit(now, retryAt)}).limited);
            QCOMPARE(at({hit(now, retryAt)}).retryAt, now + length);
            clock.set(now + length);
            const Pool over = at({hit(now, retryAt)});
            QVERIFY(!over.limited && !over.headroomKnown());
            QCOMPARE(over.retryAt, std::int64_t{0});
        }
        clock.set(now + (6 * Hour));
        const Pool renewed = at({hit(now, 0), hit(now + (4 * Hour), 0)});
        QVERIFY(renewed.limited);
        QCOMPARE(renewed.limitedAt, now + (4 * Hour));
        QCOMPARE(renewed.retryAt, now + (9 * Hour));
    }

    // A known plan reset ends the limit, sooner or later than the default hold
    // would; one that isn't after the limit leaves the default.
    void aLimitEndsWhenThePlanResets() {
        const std::string provider = ChatGPTScanner::ProviderId;
        const std::int64_t now = 1'800'000'000'000;
        const auto hit = [&provider](std::int64_t retryAt, std::int64_t resetsAt) {
            return LimitEvent{provider, "a", now, retryAt, "s", "m", "c", resetsAt};
        };
        QCOMPARE(limitEnd(hit(0, now + Hour)), now + Hour);
        QCOMPARE(limitEnd(hit(now + (7 * Hour), now + Hour)), now + Hour);
        QCOMPARE(limitEnd(hit(0, now + (3 * Day))), now + (3 * Day));
        for (const std::int64_t none : {std::int64_t{0}, now - Hour, now})
            QCOMPARE(limitEnd(hit(now + (7 * Hour), none)), now + (7 * Hour));

        // Of two at once the known reset counts, in either order.
        const auto endOf = [&provider](std::vector<LimitEvent> limits) {
            return tokenPoolsOf({provider, {}, std::move(limits), {}}, {}, now, Hour).at(0).retryAt;
        };
        QCOMPARE(endOf({hit(0, 0), hit(0, now + Hour)}), now + Hour);
        QCOMPARE(endOf({hit(0, now + Hour), hit(0, 0)}), now + Hour);

        // It survives the wire and the database, and the pool is let go then.
        const QTemporaryDir dir;
        SqliteStore db(dir.filePath("hub.db"));
        SqliteHub store(db);
        FakeClock clock(now);
        HubService hub(store, clock, {}, provider);
        IngestBatch sent;
        sent.machine = "vm";
        sent.messages = {tokenMessage("a", "a", now - Hour, 1)};
        sent.limits = {hit(0, now + Hour)};
        IngestBatch batch;
        QString error;
        QVERIFY(readBatch(QJsonDocument::fromJson(QByteArray::fromStdString(Plain::pushText(sent))).object(), &batch,
                          &error));
        batch.limits.push_back(hit(0, Reading::MaxTime + 1));
        bool stored = false;
        const IngestCount count = hub.ingest(batch, &stored);
        QVERIFY(stored);
        QCOMPARE(count.limits, 1);
        QCOMPARE(count.refused, 1);
        QCOMPARE(hub.pools().pools.at(0).retryAt, now + Hour);
        QCOMPARE(store.limits(provider).at(0).resetsAt, now + Hour);
        clock.set(now + Hour);
        QVERIFY(!hub.pools().pools.at(0).limited);
    }

    // Version 17: the limits stored before have no plan reset, and keep the default hold.
    void olderLimitsHaveNoPlanReset() {
        const QTemporaryDir dir;
        const QString path = dir.filePath("v16.db");
        {
            SqliteStore store(path);
            QSqlQuery q(store.db());
            for (const char *sql : {"ALTER TABLE limits DROP COLUMN resets_at",
                                    "INSERT INTO limits(provider, machine, account, ts, session, model, code, retry_at)"
                                    " VALUES('p', 'vm', 'a', 10, 's', 'm', 'c', 20)",
                                    "PRAGMA user_version=16"})
                QVERIFY2(q.exec(sql), sql);
        }
        SqliteStore db(path);
        QVERIFY2(db.ok(), qPrintable(db.error()));
        const std::vector<LimitEvent> limits = SqliteHub(db).latestLimits("p");
        QCOMPARE(limits.size(), std::size_t{1});
        QCOMPARE(limits[0].retryAt, std::int64_t{20});
        QCOMPARE(limits[0].resetsAt, std::int64_t{0});
        QCOMPARE(limitEnd(limits[0]), 10 + (5 * Hour));
    }

    // A machine can only mark the accounts it pushes usage for: any other
    // limit is refused, and the account isn't held.
    void aMachineLimitsOnlyItsOwnAccounts() {
        const std::string provider = ChatGPTScanner::ProviderId;
        const std::int64_t now = 1'800'000'000'000;
        const QTemporaryDir dir;
        SqliteStore db(dir.filePath("hub.db"));
        SqliteHub store(db);
        const FakeClock clock(now);
        HubService hub(store, clock, {}, provider);
        const auto push = [&hub](const std::string &machine, std::vector<PushedMessage> messages,
                                 std::vector<LimitEvent> limits) {
            bool stored = false;
            const IngestCount count = hub.ingest({machine, std::move(messages), {}, std::move(limits)}, &stored);
            return stored ? count : IngestCount{-1, -1, -1, -1, -1};
        };
        const auto limited = [&hub](const std::string &account) {
            const std::vector<Pool> pools = hub.pools().pools;
            return std::any_of(pools.begin(), pools.end(),
                               [&account](const Pool &p) { return p.account == account && p.limited; });
        };
        const auto limit = [&provider](const std::string &account) {
            return LimitEvent{provider, account, now, 0, "s", "m", "c"};
        };
        QCOMPARE(push("one", {tokenMessage("a", "mine", now - Hour, 1)}, {}).messages, 1);

        // Another machine's account, and one nobody has used.
        IngestCount count = push("two", {tokenMessage("b", "other", now - Hour, 1)}, {limit("mine"), limit("new")});
        QCOMPARE(count.refused, 2);
        QCOMPARE(count.limits, 0);
        QVERIFY(!limited("mine") && !limited("new"));

        // Its own: from an earlier push, and from the same one.
        count = push("one", {}, {limit("mine")});
        QCOMPARE(count.limits, 1);
        QCOMPARE(count.refused, 0);
        QVERIFY(limited("mine"));
        count = push("two", {tokenMessage("c", "fresh", now - Hour, 1)}, {limit("fresh"), limit("other")});
        QCOMPARE(count.limits, 2);
        QCOMPARE(count.refused, 0);
        QVERIFY(limited("fresh") && limited("other"));
    }

    // Version 14 keys readings by their account too: the rows keep their
    // numbers, an unknown account becomes '', and two accounts read in the
    // same millisecond by one machine can both be stored.
    void theReadingsGainTheirAccountInTheirKey() {
        const QTemporaryDir dir;
        const QString path = dir.filePath("v13.db");
        {
            SqliteStore store(path);
            QSqlQuery q(store.db());
            for (const char *sql :
                 {"DROP TABLE readings",
                  "CREATE TABLE readings(provider TEXT NOT NULL, machine TEXT NOT NULL DEFAULT '', ts INTEGER NOT NULL,"
                  " source TEXT NOT NULL, window TEXT NOT NULL, percent REAL NOT NULL, resets_at INTEGER,"
                  " session TEXT, account TEXT, PRIMARY KEY(provider, machine, ts, source, window))",
                  "CREATE INDEX readings_window_ts ON readings(provider, window, ts)",
                  "INSERT INTO readings(rowid, provider, machine, ts, source, window, percent, account) VALUES"
                  " (5, 'p', 'laptop', 10, 'test', 'week', 40, 'personal'),"
                  " (9, 'p', 'laptop', 20, 'test', 'week', 50, NULL)",
                  "ALTER TABLE limits DROP COLUMN resets_at", "DROP INDEX messages_provisional",
                  "ALTER TABLE messages DROP COLUMN provisional_folder", "PRAGMA user_version=13"})
                QVERIFY2(q.exec(sql), sql);
        }
        SqliteStore db(path);
        QVERIFY2(db.ok(), qPrintable(db.error()));
        QSqlQuery q(db.db());
        QVERIFY(q.exec("PRAGMA user_version") && q.next());
        QCOMPARE(q.value(0).toInt(), 18);
        QVERIFY(q.exec("SELECT rowid, account FROM readings ORDER BY rowid"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toLongLong(), qlonglong{5});
        QCOMPARE(q.value(1).toString(), QStringLiteral("personal"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toLongLong(), qlonglong{9});
        QVERIFY(!q.value(1).isNull());
        QCOMPARE(q.value(1).toString(), QString());
        QVERIFY(!q.next());

        // The work account's reading at the personal one's millisecond is new.
        SqliteHub hub(db);
        IngestBatch batch;
        batch.machine = "laptop";
        batch.readings = {poolReading("work", "week", 70, 10)};
        const std::optional<IngestWritten> written = hub.ingest(batch, 100);
        QVERIFY(written && written->readings == 1);
        QCOMPARE(hub.latestReadings().size(), std::size_t{2});
        // A machine's own store keeps both too.
        QVERIFY(db.insertReading(poolReading("other", "week", 30, 10)));
        QVERIFY(!db.insertReading(poolReading("other", "week", 30, 10)));
    }

    // What a hub took before responses named their account gets the one its
    // session was known to have by then; a machine's own rows get none.
    void aHubsOlderResponsesGainTheirAccount() {
        const QTemporaryDir dir;
        for (const bool isHub : {true, false}) {
            const QString path = dir.filePath(isHub ? "hub.db" : "allot.db");
            {
                SqliteStore store(path);
                QSqlQuery q(store.db());
                const char *const insert =
                    "INSERT INTO messages(provider, id, ts, project, session) VALUES('p', 'm1', 10, 'x', 's1'),"
                    " ('p', 'm2', 30, 'x', 's1'), ('p', 'm3', 10, 'x', 's2')";
                for (const char *sql :
                     {insert, "INSERT INTO session_accounts VALUES('p', 's1', 'a', 10), ('p', 's1', 'b', 20)",
                      "DROP INDEX messages_account_ts", "DROP INDEX messages_session_account",
                      "ALTER TABLE messages DROP COLUMN account", "ALTER TABLE messages DROP COLUMN machine",
                      "ALTER TABLE limits DROP COLUMN resets_at", "DROP INDEX messages_provisional",
                      "ALTER TABLE messages DROP COLUMN provisional_folder", "PRAGMA user_version=11"})
                    QVERIFY2(q.exec(sql), sql);
                if (isHub)
                    QVERIFY(q.exec("INSERT INTO machines VALUES('laptop', 1)"));
            }
            SqliteStore store(path);
            QVERIFY2(store.ok(), qPrintable(store.error()));
            const std::vector<SessionAccount> spans = SqliteHub(store).sessionAccounts("p");
            QCOMPARE(spans.size(), isHub ? std::size_t{2} : std::size_t{0});
            if (isHub) {
                QCOMPARE(spans[0].account, std::string("a"));
                QCOMPARE(spans[1].account, std::string("b"));
                QCOMPARE(spans[1].since, std::int64_t{30});
            }
        }
    }

    // A machine corrects only the responses it pushed: another that names one
    // of them can't move it to another project or give it an account.
    void aMachineCorrectsOnlyItsOwnResponses() {
        const QTemporaryDir dir;
        SqliteStore db(dir.filePath("hub.db"));
        SqliteHub hub(db);
        IngestBatch laptop;
        laptop.machine = "laptop";
        laptop.messages = {{"p", Message{"msg_1", 10, "shop", std::string("s1"), {}, {}, {}}, ""}};
        QVERIFY(hub.ingest(laptop, 100));
        const std::int64_t shares = db.shareGeneration("p");

        IngestBatch other = laptop;
        other.machine = "agent-2";
        other.messages[0].message.project = "blog";
        other.messages[0].account = "work";
        QVERIFY(hub.ingest(other, 200));
        std::vector<Message> rows = db.messages("p", 0);
        QCOMPARE(rows.size(), std::size_t{1});
        QCOMPARE(rows[0].project, std::string("shop"));
        QVERIFY(hub.sessionAccounts("p").empty());
        QCOMPARE(db.shareGeneration("p"), shares);

        // The machine that pushed it can.
        other.machine = "laptop";
        QVERIFY(hub.ingest(other, 300));
        rows = db.messages("p", 0);
        QCOMPARE(rows[0].project, std::string("blog"));
        QCOMPARE(hub.sessionAccounts("p").size(), std::size_t{1});
        QVERIFY(db.shareGeneration("p") > shares);
    }

    // A session is one machine's on the hub: another machine that pushes a
    // response in it, under another account, changes nothing of whose the
    // first machine's responses were.
    void anotherMachineCantMoveAMachinesSession() {
        constexpr std::int64_t now = 1'800'000'000'000;
        const QTemporaryDir dir;
        SqliteStore db(dir.filePath("hub.db"));
        SqliteHub hub(db);
        const auto response = [](const char *id, std::int64_t ago, const char *project) {
            Message m{id, now - ago, project, std::string("s1"), {}, {}, {}};
            m.tokens.output = 100;
            return m;
        };
        // The laptop's second response didn't know its account: it is the session's, as the laptop saw it.
        const IngestBatch laptop{
            "laptop",
            {{"fake", response("m1", 3 * Hour, "shop"), "personal"}, {"fake", response("m3", Hour, "shop"), ""}},
            {},
            {}};
        QVERIFY(hub.ingest(laptop, now));
        const IngestBatch other{"agent-2", {{"fake", response("m2", 2 * Hour, "blog"), "work"}}, {}, {}};
        QVERIFY(hub.ingest(other, now));

        const FakeProvider declared;
        FakeFitCache cache;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const FakeClock clock(now);
        const FakeBudgetStore budgets;
        const FleetReports fleet({declared.info()}, {hub, hub, cache, budgets}, names, clock);
        const Report personal = fleet.status("fake", "personal").report.value_or(Report());
        const ProjectUsage *shop = personal.find("shop");
        QVERIFY(shop != nullptr && personal.find("blog") == nullptr);
        QCOMPARE(shop->total.output, std::int64_t{200});
        const Report work = fleet.status("fake", "work").report.value_or(Report());
        const ProjectUsage *blog = work.find("blog");
        QVERIFY(blog != nullptr && work.find("shop") == nullptr);
        QCOMPARE(blog->total.output, std::int64_t{100});
    }

    // An empty session is still a session, and one machine's: two machines'
    // responses in empty sessions keep their own accounts apart on the hub.
    // A response with no session stays in none.
    void aMachinesEmptySessionIsItsOwn() {
        const QTemporaryDir dir;
        SqliteStore db(dir.filePath("hub.db"));
        SqliteHub hub(db);
        const auto answered = [](const char *id, std::int64_t ts, std::optional<std::string> session,
                                 const char *account) {
            return PushedMessage{"p", Message{id, ts, "x", std::move(session), {}, {}, {}}, account};
        };
        QVERIFY(hub.ingest({"laptop", {answered("m1", 10, "", "a"), answered("m3", 30, {}, "a")}, {}, {}}, 100));
        QVERIFY(hub.ingest({"vm-1", {answered("m2", 20, "", "b")}, {}, {}}, 100));

        const std::vector<SessionAccount> spans = hub.sessionAccounts("p");
        QCOMPARE(spans.size(), std::size_t{2});
        QVERIFY(spans[0].session != spans[1].session);
        std::map<std::string, std::string> accountOf;
        for (const SessionAccount &span : spans)
            accountOf[span.session] = span.account;
        const std::vector<Message> read = hub.messages("p", 0);
        QCOMPARE(read.size(), std::size_t{3});
        QVERIFY(read[0].session && read[1].session && !read[2].session);
        const std::string laptop = read[0].session.value_or("");
        const std::string vm = read[1].session.value_or("");
        QVERIFY(!laptop.empty() && accountOf[laptop] == "a");
        QVERIFY(!vm.empty() && accountOf[vm] == "b");
        QCOMPARE(hub.lastMessageAt("p", laptop), std::int64_t{10});
        QCOMPARE(hub.lastMessageAt("p", vm), std::int64_t{20});
        // A machine's own store reads them as they were.
        const std::vector<Message> stored = db.messages("p", 0);
        QVERIFY(stored[0].session == std::optional<std::string>("") && stored[1].session == stored[0].session);
    }

    // A machine's session is told from another's whatever their names hold:
    // a machine named like another's name and the start of its session
    // doesn't share that session, in the responses, the accounts or the
    // readings.
    void machinesWhoseNamesRunTogetherKeepTheirSessions() {
        const QTemporaryDir dir;
        SqliteStore db(dir.filePath("hub.db"));
        SqliteHub hub(db);
        const std::string unit(1, '\x1f');
        const auto batch = [](const std::string &machine, const std::string &session, std::int64_t ts,
                              const char *account) {
            Reading reading = poolReading(account, "week", 10, ts);
            reading.session = session;
            return IngestBatch{
                machine, {{"p", Message{"m" + machine, ts, "x", session, {}, {}, {}}, account}}, {reading}, {}};
        };
        QVERIFY(hub.ingest(batch("alice" + unit + "x", "y", 10, "a"), 100));
        QVERIFY(hub.ingest(batch("alice", "x" + unit + "y", 20, "b"), 100));

        const std::vector<SessionAccount> spans = hub.sessionAccounts("p");
        QCOMPARE(spans.size(), std::size_t{2});
        QVERIFY(spans[0].session != spans[1].session);
        const std::vector<Message> read = hub.messages("p", 0);
        QCOMPARE(read.size(), std::size_t{2});
        QVERIFY(read[0].session && read[1].session);
        const std::string first = read[0].session.value_or("");
        const std::string second = read[1].session.value_or("");
        QVERIFY(first != second);
        QCOMPARE(hub.lastMessageAt("p", first), std::int64_t{10});
        QCOMPARE(hub.lastMessageAt("p", second), std::int64_t{20});
        ReadingQuery query;
        query.provider = "p";
        query.window = "week";
        const std::vector<Reading> readings = hub.readings(query);
        QCOMPARE(readings.size(), std::size_t{2});
        QVERIFY(readings[0].session == first && readings[1].session == second);
        const std::optional<Reading> latest = hub.latestReading(readings[0]);
        QVERIFY(latest && latest->ts == 10);
    }

    // What a hub took before it knew who pushed what belongs to the one
    // machine whose readings carry its session; the rest to no machine, so no
    // push can correct them.
    void aHubsOlderResponsesGainTheirMachine() {
        const QTemporaryDir dir;
        const QString path = dir.filePath("hub.db");
        {
            SqliteStore store(path);
            QSqlQuery q(store.db());
            // s1 was read on the laptop alone, s2 on two machines, s3 on none.
            for (const char *sql :
                 {"INSERT INTO messages(provider, id, ts, project, session) VALUES('p', 'm1', 10, 'x', 's1'),"
                  " ('p', 'm2', 20, 'x', 's2'), ('p', 'm3', 30, 'x', 's3')",
                  "INSERT INTO readings(provider, machine, ts, source, window, percent, session) VALUES"
                  " ('p', 'laptop', 1, 'line', 'week', 1, 's1'), ('p', 'laptop', 2, 'line', 'week', 1, 's1'),"
                  " ('p', 'laptop', 3, 'line', 'week', 1, 's2'), ('p', 'vm-1', 3, 'line', 'week', 1, 's2')",
                  "INSERT INTO machines VALUES('laptop', 1), ('vm-1', 1)", "DROP INDEX messages_session_account",
                  "ALTER TABLE messages DROP COLUMN machine", "ALTER TABLE limits DROP COLUMN resets_at",
                  "DROP INDEX messages_provisional", "ALTER TABLE messages DROP COLUMN provisional_folder",
                  "PRAGMA user_version=12"})
                QVERIFY2(q.exec(sql), sql);
        }
        SqliteStore store(path);
        QVERIFY2(store.ok(), qPrintable(store.error()));
        SqliteHub hub(store);
        IngestBatch resent;
        resent.machine = "laptop";
        resent.messages = {{"p", Message{"m1", 10, "y", {}, {}, {}, {}}, ""},
                           {"p", Message{"m2", 20, "y", {}, {}, {}, {}}, ""},
                           {"p", Message{"m3", 30, "y", {}, {}, {}, {}}, ""}};
        QVERIFY(hub.ingest(resent, 100));
        // In time order: m1, m2, m3.
        const auto stored = store.messages("p", 0);
        std::vector<std::string> projects;
        projects.reserve(stored.size());
        for (const Message &m : stored)
            projects.push_back(m.project);
        QVERIFY((projects == std::vector<std::string>{"y", "x", "x"}));
    }

    // Two processes that open an older database at once upgrade it once: the
    // one that read the old version and then waited for the other's lock
    // finds the upgrade done, and doesn't take its steps again.
    void anUpgradeAnotherProcessFinishedIsntTakenAgain() {
        const QTemporaryDir dir;
        const QString path = dir.filePath("v12.db");
        {
            SqliteStore store(path);
            QSqlQuery q(store.db());
            QVERIFY(q.exec("DROP INDEX messages_session_account"));
            QVERIFY(q.exec("ALTER TABLE messages DROP COLUMN machine"));
            QVERIFY(q.exec("ALTER TABLE limits DROP COLUMN resets_at"));
            QVERIFY(q.exec("DROP INDEX messages_provisional"));
            QVERIFY(q.exec("ALTER TABLE messages DROP COLUMN provisional_folder"));
            QVERIFY(q.exec("PRAGMA user_version=12"));
        }
        // The other process holds the lock, upgraded, until a moment after
        // this one has read the version: it waits for the lock to commit.
        QSemaphore locked;
        bool upgraded = false;
        auto other = QtConcurrent::run([&path, &locked, &upgraded] {
            {
                QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "other-process");
                db.setDatabaseName(path);
                const bool open = db.open();
                QSqlQuery q(db);
                upgraded = open && q.exec("BEGIN IMMEDIATE") && q.exec("ALTER TABLE messages ADD COLUMN machine TEXT")
                           && q.exec("PRAGMA user_version=14");
                locked.release();
                QThread::msleep(500);
                upgraded = q.exec(upgraded ? "COMMIT" : "ROLLBACK") && upgraded;
            }
            QSqlDatabase::removeDatabase("other-process");
        });
        locked.acquire();
        const SqliteStore store(path);
        other.waitForFinished();
        QVERIFY(upgraded);
        QVERIFY2(store.ok(), qPrintable(store.error()));
    }

    // The table of readings is rebuilt with the rows' numbers as they were, or
    // the push cursor, which is one, would skip readings or send them again.
    void theReadingsKeepTheirNumbersWhenTheyGainAMachine() {
        const QTemporaryDir dir;
        const QString path = dir.filePath("v10.db");
        {
            SqliteStore store(path);
            for (int i = 1; i <= 3; ++i)
                QVERIFY(store.insertReading(poolReading("main", "week", 10.0 * i, i)));
            QSqlQuery q(store.db());
            constexpr const char *createOld =
                "CREATE TABLE old(provider TEXT NOT NULL, ts INTEGER NOT NULL, source TEXT NOT NULL,"
                " window TEXT NOT NULL, percent REAL NOT NULL, resets_at INTEGER, session TEXT, account TEXT,"
                " PRIMARY KEY(provider, ts, source, window))";
            // The first row is gone, so the numbers don't start at 1.
            constexpr const char *copyReadings =
                "INSERT INTO old(rowid, provider, ts, source, window, percent, resets_at, session, account)"
                " SELECT rowid, provider, ts, source, window, percent, resets_at, session, account FROM readings"
                " WHERE ts > 1";
            for (const char *sql :
                 {createOld, copyReadings, "DROP TABLE readings", "ALTER TABLE old RENAME TO readings",
                  "CREATE INDEX readings_window_ts ON readings(provider, window, ts)", "DROP INDEX messages_account_ts",
                  "DROP INDEX messages_session_account", "ALTER TABLE messages DROP COLUMN account",
                  "ALTER TABLE messages DROP COLUMN machine", "ALTER TABLE limits DROP COLUMN resets_at",
                  "DROP INDEX messages_provisional", "ALTER TABLE messages DROP COLUMN provisional_folder",
                  "PRAGMA user_version=10"})
                QVERIFY2(q.exec(sql), sql);
            QVERIFY(store.setPushCursor("p", {0, 2}));
        }
        const SqliteStore store(path);
        QVERIFY2(store.ok(), qPrintable(store.error()));
        const Outgoing rows = store.pending("p", store.pushCursor("p"), 10);
        QCOMPARE(rows.readings.size(), std::size_t{1});
        QCOMPARE(rows.readings.front().first, std::int64_t{3});
        QCOMPARE(rows.readings.front().second.percent, 30.0);
    }

    // An account's report adds up every machine's usage under the account's
    // name in the fleet, and leaves out what is another's or nobody's.
    void aFleetReportAddsUpAnAccountsMachines() {
        const std::int64_t now = 1'800'000'000'000;
        const FakeProvider declared;
        FakeUsageStore usage;
        const auto used = [&usage](const char *project, const char *session, std::int64_t output) {
            Message m;
            m.ts = now - Hour;
            m.project = project;
            m.session = session;
            m.tokens.output = output;
            usage.responses.append(m);
        };
        used("shop", "laptop-1", 100);
        used("shop", "vm-1", 200);
        used("blog", "vm-2", 300);
        used("other", "work-1", 400);
        used("lost", "unknown", 500);
        Reading level = poolReading("main", "fake.week", 60, now - Minute, now + Day);
        level.provider = "fake";
        usage.stored = {level};
        FakeHubStore hub;
        // The laptop calls "main" what the machines of the cluster call "personal".
        hub.sessions = {{"laptop-1", "main", now - Hour, "fake"},
                        {"vm-1", "personal", now - Hour, "fake"},
                        {"vm-2", "personal", now - Hour, "fake"},
                        {"work-1", "work", now - Hour, "fake"}};
        hub.latest = {level};
        hub.aliases = {{"main", "personal"}};
        hub.pushed = {{"laptop", now}, {"vm", now - 5}};
        FakeFitCache cache;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const FakeClock clock(now);
        const FakeBudgetStore budgets;
        const FleetReports fleet({declared.info()}, {hub, usage, cache, budgets}, names, clock);

        const FleetReports::Answer answer = fleet.status("fake", "personal");
        QVERIFY(answer.report.has_value());
        QVERIFY(answer.problem == FleetReports::Problem::None);
        const Report report = answer.report.value_or(Report());
        QCOMPARE(report.account.id, std::string("personal"));
        QCOMPARE(report.primary().current, 60.0);
        const auto tokens = [&report](const char *project) {
            const ProjectUsage *found = report.find(project);
            return found == nullptr ? std::int64_t{-1} : found->usage("fake.week").tokens.output;
        };
        QCOMPARE(tokens("shop"), std::int64_t{300});
        QCOMPARE(tokens("blog"), std::int64_t{300});
        // Another account's project and nobody's aren't in it, all-time totals and all.
        QVERIFY(report.find("other") == nullptr);
        QVERIFY(report.find("lost") == nullptr);
        QCOMPARE(report.find("shop")->total.output, std::int64_t{300});
        QCOMPARE(report.find("shop")->lastActive, now - Hour);
        QCOMPARE(report.find("shop")->usage("fake.week").percent, 30.0);
        QCOMPARE(answer.machines.size(), std::size_t{2});
        const QJsonObject json = statusJson(answer);
        QCOMPARE(json.value("machines").toArray().size(), 2);
        QCOMPARE(json.value("account").toObject().value("id").toString(), QString("personal"));
        // The windows are in maps too, beside the keys of their own.
        const QJsonObject windowReports = json.value("windowReports").toObject();
        QCOMPARE(windowReports.keys(), (QStringList{"fake.day", "fake.week"}));
        QCOMPARE(windowReports.value("fake.week").toObject().value("percent").toDouble(), 60.0);
        QCOMPARE(windowReports.value("fake.week"), json.value("fake.week"));
        QCOMPARE(windowReports.value("fake.day"), json.value("fake.day"));
        const QJsonArray projects = json.value("projects").toArray();
        QCOMPARE(projects.size(), static_cast<qsizetype>(report.projects.size()));
        for (const auto &project : projects) {
            const QJsonObject windowUsage = project.toObject().value("windowUsage").toObject();
            QCOMPARE(windowUsage.keys(), (QStringList{"fake.day", "fake.week"}));
            QCOMPARE(windowUsage.value("fake.week").toObject().value("percent").toDouble(), 30.0);
            QCOMPARE(windowUsage.value("fake.week"), project.toObject().value("fake.week"));
            QCOMPARE(windowUsage.value("fake.day"), project.toObject().value("fake.day"));
        }

        // The name one machine has for it is not an account of the fleet.
        QVERIFY(!fleet.status("fake", "main").report);
        QVERIFY(fleet.status("fake", "main").problem == FleetReports::Problem::NoSuchAccount);
        QVERIFY((fleet.status("fake", "main").known == std::set<std::string>{"personal", "work"}));
        QVERIFY(!fleet.status("fake", "").report);
        QVERIFY(fleet.status("nope", "personal").problem == FleetReports::Problem::NoSuchProvider);
        QVERIFY(fleet.status("nope", "personal").known == std::set<std::string>{"fake"});

        // The account ran out before its sessions answered: what they used is still its own.
        Reading hit = poolReading("main", "fake.week", 100, now - (2 * Hour), now + Day);
        hit.provider = "fake";
        hit.source = std::string(Sources::LimitHit);
        hit.session = "laptop-1";
        usage.stored = {hit};
        const Report out = fleet.status("fake", "personal").report.value_or(Report());
        QCOMPARE(out.primary().current, 100.0);
        QVERIFY(out.find("shop") != nullptr);
        QCOMPARE(out.find("shop")->usage("fake.week").tokens.output, std::int64_t{300});
        QCOMPARE(out.find("shop")->total.output, std::int64_t{300});
    }

    // Near holds low; over and the reserve hold low and normal; high and
    // critical always start. Priorities are named as a dispatcher sends them.
    void theDispatchRuleHoldsWorkByPriority() {
        using V = BudgetVerdict;
        const std::array<Priority, 4> priorities{Priority::Low, Priority::Normal, Priority::High, Priority::Critical};
        const std::vector<std::pair<V, std::array<bool, 4>>> matrix{{V::Ok, {true, true, true, true}},
                                                                    {V::Near, {false, true, true, true}},
                                                                    {V::Over, {false, false, true, true}},
                                                                    {V::Reserve, {false, false, true, true}}};
        for (const auto &[verdict, allowed] : matrix)
            for (std::size_t i = 0; i < priorities.size(); ++i)
                QVERIFY2(dispatchAllowed(verdict, priorities.at(i)) == allowed.at(i),
                         qPrintable(toQt(std::string(verdictName(verdict))) + " "
                                    + toQt(std::string(priorityName(priorities.at(i))))));
        for (const Priority priority : priorities)
            QVERIFY(priorityNamed(priorityName(priority)) == priority);
        QVERIFY(!priorityNamed("urgent"));
        QVERIFY(!priorityNamed(""));
        QVERIFY(!priorityNamed("High"));
        QCOMPARE(std::string(verdictName(V::Reserve)), std::string("reserve"));
        QCOMPARE(std::string(verdictName(V::Ok)), std::string("ok"));
    }

    // The worst window decides, among the windows of the work's models; the
    // reserve outranks a budget, and the reset is the latest of the windows
    // behind the verdict. Stale readings let everything start.
    void aDispatchDecisionIsItsWorstWindows() {
        const std::int64_t now = 1'800'000'000'000;
        Report report = dispatchReport(now);
        const std::int64_t weekReset = report.windows[0].resetsAt;
        const std::int64_t dayReset = report.windows[1].resetsAt;
        ProjectUsage shop;
        shop.path = "shop";
        WindowUsage &week = shop.windows["fake.week"];
        week.percent = 30;
        week.budget = 35;
        WindowUsage &day = shop.windows["fake.day"];
        day.percent = 50;
        day.budget = 10;

        // Without a group, only the windows of every model: the week, near.
        QCOMPARE(dispatchWindows(report, "").size(), std::size_t{1});
        QCOMPARE(dispatchWindows(report, "big-1").size(), std::size_t{2});
        QCOMPARE(dispatchWindows(report, "small").size(), std::size_t{1});
        DispatchDecision d = decideDispatch(report, &shop, {Priority::Normal, "", true});
        QVERIFY(d.verdict == BudgetVerdict::Near);
        QVERIFY(d.allow && d.fresh);
        QVERIFY(d.windows == std::vector<std::string>{"fake.week"});
        QCOMPARE(d.resetsAt, weekReset);
        QVERIFY(!decideDispatch(report, &shop, {Priority::Low, "", true}).allow);

        // The big models' work counts the day too, which is over.
        d = decideDispatch(report, &shop, {Priority::Normal, "big", true});
        QVERIFY(d.verdict == BudgetVerdict::Over);
        QVERIFY(!d.allow);
        QVERIFY(d.windows == std::vector<std::string>{"fake.day"});
        QCOMPARE(d.resetsAt, dayReset);
        QVERIFY(decideDispatch(report, &shop, {Priority::High, "big", true}).allow);

        // The reserve outranks the day's budget; over in both, the later reset.
        week.reserve = "reached";
        d = decideDispatch(report, &shop, {Priority::Normal, "big", true});
        QVERIFY(d.verdict == BudgetVerdict::Reserve);
        QVERIFY(d.windows == std::vector<std::string>{"fake.week"});
        QVERIFY(!d.allow);
        QVERIFY(decideDispatch(report, &shop, {Priority::Critical, "big", true}).allow);
        week.reserve.clear();
        week.percent = 40;
        d = decideDispatch(report, &shop, {Priority::Normal, "big", true});
        QVERIFY((d.windows == std::vector<std::string>{"fake.week", "fake.day"}));
        QCOMPARE(d.resetsAt, std::max(weekReset, dayReset));

        // Stale: the verdict stands, and every priority starts.
        d = decideDispatch(report, &shop, {Priority::Low, "big", false});
        QVERIFY(d.verdict == BudgetVerdict::Over);
        QVERIFY(d.allow && !d.fresh);

        // Work of no project: only the plan's reserve holds it (line at 55%).
        QVERIFY(decideDispatch(report, nullptr, {Priority::Low, "", true}).verdict == BudgetVerdict::Ok);
        QCOMPARE(decideDispatch(report, nullptr, {Priority::Low, "", true}).resetsAt, std::int64_t{0});
        report.windows[0].reserve = 45;
        QVERIFY(decideDispatch(report, nullptr, {Priority::Low, "", true}).verdict == BudgetVerdict::Near);
        report.windows[0].current = 60;
        d = decideDispatch(report, nullptr, {Priority::Normal, "", true});
        QVERIFY(d.verdict == BudgetVerdict::Reserve);
        QVERIFY(!d.allow);
        QVERIFY(decideDispatch(report, nullptr, {Priority::High, "", true}).allow);

        // A provider with no window of every model is looked at whole.
        Report filtered = report;
        filtered.windows.erase(filtered.windows.begin());
        QCOMPARE(dispatchWindows(filtered, "").size(), std::size_t{1});
        QVERIFY(dispatchWindows(filtered, "small").empty());
        QVERIFY(decideDispatch(filtered, &shop, {Priority::Normal, "", true}).verdict == BudgetVerdict::Over);
        QVERIFY(decideDispatch(filtered, &shop, {Priority::Low, "small", true}).allow);
    }

    // The hub checks a project by its usage over every machine and its own
    // budgets: a project's own, the default, merges and the reserve; the
    // account's pool says whether the readings are fresh.
    void theFleetsDispatchCheckUsesTheHubsBudgets() {
        DispatchFleet f;
        const FleetReports::BudgetAnswer shop = f.ask("shop");
        QVERIFY(shop.problem == FleetReports::Problem::None);
        QVERIFY(shop.decision.verdict == BudgetVerdict::Near);
        QVERIFY(shop.decision.allow && shop.decision.fresh);
        QCOMPARE(shop.decision.resetsAt, DispatchFleet::Now + Day);
        QVERIFY(!f.ask("shop", Priority::Low).decision.allow);
        QVERIFY(f.ask("blog").decision.verdict == BudgetVerdict::Over);
        QVERIFY(!f.ask("blog").decision.allow);
        QVERIFY(f.ask("blog", Priority::High).decision.allow);
        // A project with no usage yet is held to the default budget; none is free.
        QVERIFY(f.ask("new", Priority::Low).decision.verdict == BudgetVerdict::Ok);
        QVERIFY(f.ask("new", Priority::Low).decision.allow);
        QVERIFY(f.ask("", Priority::Low).decision.verdict == BudgetVerdict::Ok);
        // A merged project is the one it ended up in.
        QVERIFY(!f.budgets.stored.merge("old", "blog"));
        QVERIFY(f.ask("old").decision.verdict == BudgetVerdict::Over);
        QCOMPARE(f.ask("old").question.project, std::string("old"));

        // The reserve (held back above 55%) holds every project but its users.
        f.budgets.stored.setReserve(Budget::of({{"fake.week", 45}}));
        QVERIFY(f.ask("new").decision.verdict == BudgetVerdict::Reserve);
        QVERIFY(f.ask("").decision.verdict == BudgetVerdict::Reserve);
        QVERIFY(f.ask("blog").decision.verdict == BudgetVerdict::Reserve);
        QVERIFY(f.ask("", Priority::High).decision.allow);
        f.budgets.stored.setReserveUser("new", true);
        QVERIFY(f.ask("new", Priority::Low).decision.verdict == BudgetVerdict::Ok);

        // Readings older than the pool's freshness, or none: stale, and it fails open.
        f.hub.fresh = 30'000;
        QVERIFY(!f.ask("blog", Priority::Low).decision.fresh);
        QVERIFY(f.ask("blog", Priority::Low).decision.allow);
        QVERIFY(f.ask("blog", Priority::Low).decision.verdict == BudgetVerdict::Reserve);
        f.hub.fresh = 0;
        QVERIFY(f.ask("blog").decision.fresh);
        f.hub.latest.clear();
        QVERIFY(!f.ask("blog").decision.fresh);

        // Unknown plans, and budgets the hub can't read.
        QVERIFY(f.ask("blog", Priority::Normal, "main").problem == FleetReports::Problem::NoSuchAccount);
        QVERIFY(f.ask("blog", Priority::Normal, "main").known == std::set<std::string>{"personal"});
        QVERIFY(f.fleet.budget({"nope", "personal", "", Priority::Normal, ""}).problem
                == FleetReports::Problem::NoSuchProvider);
        f.budgets.failure = "broken";
        QVERIFY(f.ask("blog").problem == FleetReports::Problem::NoBudgets);
        QVERIFY(f.fleet.status("fake", "personal").problem == FleetReports::Problem::NoBudgets);
        QVERIFY(!f.fleet.status("fake", "personal").report);
    }

    // GET /v1/budget answers a dispatcher who may read the pools, as JSON;
    // a question that isn't one is refused, and every answer is counted.
    void theHubAnswersTheDispatchCheck() {
        DispatchFleet f;
        HubService service(f.hub, f.clock);
        HubMetrics metrics;
        const Anyone anyone;
        HubServer server(service, f.fleet, anyone, &metrics);
        HubListen where;
        where.port = 0;
        QString error;
        QVERIFY2(server.listen(where, &error), qPrintable(error));
        const auto get = [&server](const QByteArray &query) { return hubGet(server.port(), "/v1/budget" + query); };

        auto [status, body] = get("?provider=fake&account=personal&project=blog&priority=high");
        QCOMPARE(status, QByteArray("HTTP/1.1 200 OK"));
        QCOMPARE(body.value("verdict").toString(), QString("over"));
        QCOMPARE(body.value("allow").toBool(), true);
        QCOMPARE(body.value("fresh").toBool(), true);
        QCOMPARE(body.value("stale").toBool(), false);
        QCOMPARE(body.value("resetsAt").toInteger(), DispatchFleet::Now + Day);
        QCOMPARE(body.value("project").toString(), QString("blog"));
        QCOMPARE(body.value("priority").toString(), QString("high"));
        QCOMPARE(body.value("provider").toString(), QString("fake"));
        QCOMPARE(body.value("account").toString(), QString("personal"));
        QVERIFY2(body.value("reason").toString().contains("over budget in fake.week"),
                 qPrintable(body.value("reason").toString()));
        std::tie(status, body) = get("?provider=fake&account=personal&project=new");
        QCOMPARE(body.value("priority").toString(), QString("normal"));
        QCOMPARE(body.value("verdict").toString(), QString("ok"));
        QVERIFY(body.value("resetsAt").isNull());
        QCOMPARE(body.value("reason").toString(), QString("within budget; normal priority may start"));
        std::tie(status, body) = get("?provider=fake&account=personal&project=blog&priority=low");
        QCOMPARE(body.value("allow").toBool(), false);
        QVERIFY(body.value("reason").toString().endsWith("low priority waits"));

        QCOMPARE(get("?provider=fake").first, QByteArray("HTTP/1.1 400 Bad Request"));
        QCOMPARE(get("?provider=fake&account=personal&priority=urgent").first, QByteArray("HTTP/1.1 400 Bad Request"));
        QCOMPARE(get("?provider=fake&account=personal&priority=").first, QByteArray("HTTP/1.1 400 Bad Request"));
        QCOMPARE(get("?provider=nope&account=personal").first, QByteArray("HTTP/1.1 404 Not Found"));
        std::tie(status, body) = get("?provider=fake&account=main");
        QCOMPARE(status, QByteArray("HTTP/1.1 404 Not Found"));
        QVERIFY(body.value("error").toString().contains("there are: personal"));

        // Stale: allowed, and said so.
        f.hub.latest.clear();
        std::tie(status, body) = get("?provider=fake&account=personal&project=blog&priority=low");
        QCOMPARE(body.value("allow").toBool(), true);
        QCOMPARE(body.value("stale").toBool(), true);
        QVERIFY(body.value("reason").toString().contains("fail-open"));

        f.budgets.failure = "broken";
        QCOMPARE(get("?provider=fake&account=personal").first, QByteArray("HTTP/1.1 503 Service Unavailable"));
        QCOMPARE(hubGet(server.port(), "/v1/status?provider=fake&account=personal").first,
                 QByteArray("HTTP/1.1 503 Service Unavailable"));

        // Nobody it doesn't know may ask.
        const Nobody nobody;
        HubServer closed(service, f.fleet, nobody, &metrics);
        QVERIFY2(closed.listen(where, &error), qPrintable(error));
        QCOMPARE(hubGet(closed.port(), "/v1/budget?provider=fake&account=personal").first,
                 QByteArray("HTTP/1.1 401 Unauthorized"));

        const QByteArrayList lines = metrics.text(service.pools(), true, false).split('\n');
        for (const char *line : {R"(allot_hub_requests_total{route="/v1/budget",status="200"} 4)",
                                 R"(allot_hub_requests_total{route="/v1/budget",status="400"} 3)",
                                 R"(allot_hub_requests_total{route="/v1/budget",status="404"} 2)",
                                 R"(allot_hub_requests_total{route="/v1/budget",status="503"} 1)",
                                 R"(allot_hub_requests_total{route="/v1/budget",status="401"} 1)"})
            QVERIFY2(lines.contains(line), line);
    }

    // The three strategies order fresh accounts that may start: the soonest
    // reset of the longest window (more left first on a tie), the most
    // left, or the dispatcher's own order.
    void selectionStrategiesOrderFreshAccounts() {
        const std::int64_t now = 1'800'000'000'000;
        const std::int64_t week = 7 * Day;
        const std::int64_t five = 5 * Hour;
        const std::vector<CandidateState> candidates{
            selectKnown("b", 0, {selectWindow("w", 20, now + (3 * Day), week), selectWindow("s", 0, 0, five, true)}),
            selectKnown("a", 1,
                        {selectWindow("w", 70, now + Day, week), selectWindow("s", 10, now + Hour, five, true)}),
            selectKnown("c", 2, {selectWindow("w", 50, now + (2 * Day), week)}),
            selectKnown("d", 3, {selectWindow("w", 40, now + (2 * Day), week)}),
        };
        QCOMPARE(candidates[1].headroom.value_or(-1), 30.0);
        QCOMPARE(candidates[1].resetsAt, now + Day);
        QCOMPARE(candidates[1].longest, std::string("w"));
        QVERIFY(!candidates[1].coldStart && !candidates[1].spillover);
        using S = SelectStrategy;
        QVERIFY((rankedIds(rankCandidates(candidates, {S::DrainSoonestReset, true}))
                 == std::vector<std::string>{"a", "d", "c", "b"}));
        QVERIFY((rankedIds(rankCandidates(candidates, {S::Balance, false}))
                 == std::vector<std::string>{"b", "d", "c", "a"}));
        QVERIFY((rankedIds(rankCandidates(candidates, {S::Sequential, false}))
                 == std::vector<std::string>{"b", "a", "c", "d"}));
        const Selection chosen = summarizeSelection(rankCandidates(candidates, {S::DrainSoonestReset, true}));
        QVERIFY(chosen.allow && chosen.fresh);
        QVERIFY(chosen.verdict == BudgetVerdict::Ok);
        QCOMPARE(chosen.resetsAt, std::int64_t{0});

        for (const S strategy : {S::DrainSoonestReset, S::Sequential, S::Balance})
            QVERIFY(strategyNamed(strategyName(strategy)) == strategy);
        QVERIFY(!strategyNamed("drain"));
        QVERIFY(tierNamed("api") == CandidateTier::Overflow);
        QVERIFY(tierNamed("overflow") == CandidateTier::Overflow);
        QVERIFY(tierNamed("subscription") == CandidateTier::Subscription);
        QCOMPARE(std::string(tierName(CandidateTier::Overflow)), std::string("overflow"));
        QVERIFY(!tierNamed("API"));
    }

    // An account whose start-on-use window hasn't started goes after the
    // running ones when cold starts are avoided; a burst window (6 hours or
    // less) at 80% or holding it yields to an account with room in its own.
    void selectionAvoidsColdStartsAndSpentBurstWindows() {
        const std::int64_t now = 1'800'000'000'000;
        const std::int64_t week = 7 * Day;
        const std::int64_t five = 5 * Hour;
        const std::vector<CandidateState> cold{
            selectKnown("idle", 0, {selectWindow("w", 0, 0, week, true), selectWindow("s", 0, 0, five, true)}),
            selectKnown("busy", 1, {selectWindow("w", 60, now + (3 * Day), week, true)}),
        };
        QVERIFY(cold[0].coldStart);
        QCOMPARE(cold[0].headroom.value_or(-1), 100.0);
        QCOMPARE(cold[0].resetsAt, std::int64_t{0});
        QVERIFY(!cold[0].windows[0].active);
        using S = SelectStrategy;
        QVERIFY((rankedIds(rankCandidates(cold, {S::Balance, true})) == std::vector<std::string>{"busy", "idle"}));
        QVERIFY((rankedIds(rankCandidates(cold, {S::Balance, false})) == std::vector<std::string>{"idle", "busy"}));
        QVERIFY((rankedIds(rankCandidates(cold, {S::Sequential, true})) == std::vector<std::string>{"busy", "idle"}));

        DispatchDecision nearInBurst;
        nearInBurst.verdict = BudgetVerdict::Near;
        nearInBurst.fresh = true;
        nearInBurst.windows = {"s"};
        const std::vector<CandidateState> bursts{
            selectKnown("spent", 0, {selectWindow("w", 10, now + Day, week), selectWindow("s", 85, now + Hour, five)}),
            selectKnown("held", 1, {selectWindow("w", 10, now + Day, week), selectWindow("s", 50, now + Hour, five)},
                        nearInBurst),
            selectKnown("room", 2,
                        {selectWindow("w", 60, now + (4 * Day), week), selectWindow("s", 10, now + Hour, five)}),
            selectKnown("long", 3, {selectWindow("w", 85, now + (5 * Day), week)}),
        };
        QVERIFY(bursts[0].spillover && bursts[1].spillover);
        QVERIFY(!bursts[2].spillover && !bursts[3].spillover);
        QVERIFY((rankedIds(rankCandidates(bursts, {S::DrainSoonestReset, true}))
                 == std::vector<std::string>{"room", "long", "held", "spent"}));
    }

    // Subscriptions that may start go first: fresh ones, then stale or
    // unknown in the dispatcher's order; overflow next, only when no
    // subscription may start; the held ones last, the first to free up first.
    void selectionTiersStaleAndHeldCandidates() {
        const std::int64_t now = 1'800'000'000'000;
        const std::int64_t week = 7 * Day;
        const auto held = [](BudgetVerdict verdict, std::int64_t resetsAt) {
            DispatchDecision d;
            d.verdict = verdict;
            d.fresh = true;
            d.allow = false;
            d.resetsAt = resetsAt;
            d.windows = {"w"};
            return d;
        };
        DispatchDecision stale;
        stale.verdict = BudgetVerdict::Over;
        const CandidateState api =
            overflowCandidate({"api", "metered", "default", "", CandidateTier::Overflow}, 0, Priority::Normal);
        const CandidateState unknown =
            unknownCandidate({"unseen", "fake", "nobody", "", CandidateTier::Subscription}, 1, Priority::Normal);
        const CandidateState old = selectKnown("old", 2, {selectWindow("w", 90, now + Day, week)}, stale);
        const CandidateState later = selectKnown("later", 3, {selectWindow("w", 90, now + Day, week)},
                                                 held(BudgetVerdict::Over, now + (2 * Day)));
        const CandidateState never =
            selectKnown("never", 4, {selectWindow("w", 90, 0, week)}, held(BudgetVerdict::Reserve, 0));
        const CandidateState soon =
            selectKnown("soon", 5, {selectWindow("w", 90, now + Day, week)}, held(BudgetVerdict::Near, now + Day));
        const CandidateState fresh = selectKnown("fresh", 6, {selectWindow("w", 95, now + (6 * Day), week)});

        QVERIFY(api.decision.allow && api.fresh() && !api.headroom);
        QVERIFY(unknown.decision.allow && !unknown.fresh() && !unknown.known && !unknown.headroom);
        QVERIFY(old.decision.allow && !old.fresh());
        QCOMPARE(old.headroom.value_or(-1), 10.0);
        QCOMPARE(later.resetsAt, now + (2 * Day));
        const SelectOptions options;
        const std::vector<CandidateState> all{api, unknown, old, later, never, soon, fresh};
        QVERIFY((rankedIds(rankCandidates(all, options))
                 == std::vector<std::string>{"fresh", "unseen", "old", "api", "soon", "later", "never"}));
        QVERIFY(summarizeSelection(rankCandidates(all, options)).fresh);

        // Stale before overflow: a stale subscription may start.
        Selection chosen = summarizeSelection(rankCandidates({api, old, later}, options));
        QVERIFY(chosen.allow && !chosen.fresh);
        // Overflow only when every subscription is held.
        const std::vector<CandidateState> overflow = rankCandidates({later, api, soon}, options);
        QCOMPARE(overflow.front().candidate.id, std::string("api"));
        chosen = summarizeSelection(overflow);
        QVERIFY(chosen.allow && chosen.fresh);
        QCOMPARE(chosen.resetsAt, std::int64_t{0});

        // None may start: the worst verdict, and the earliest reset that lets one.
        chosen = summarizeSelection(rankCandidates({later, never, soon}, options));
        QVERIFY(!chosen.allow && chosen.fresh);
        QVERIFY(chosen.verdict == BudgetVerdict::Reserve);
        QCOMPARE(chosen.resetsAt, now + Day);
        chosen = summarizeSelection(rankCandidates({never}, options));
        QCOMPARE(chosen.resetsAt, std::int64_t{0});
    }

    // A candidate's windows are the ones its group counts, as its pool read
    // them; a start-on-use window with no reading in a fresh pool is one
    // nothing was sent in yet.
    void selectionReadsTheWindowsOfTheGroup() {
        const std::int64_t now = 1'800'000'000'000;
        Report report = dispatchReport(now);
        report.windows[0].spec.reset = WindowSpec::Reset::OnUse;
        Pool pool;
        pool.provider = "fake";
        pool.account = "personal";
        pool.fresh = true;
        pool.windows = {readWindow("fake.day", 40, now + Hour, now - Minute)};
        std::vector<SelectWindow> windows = candidateWindows(report, "big", &pool);
        QCOMPARE(windows.size(), std::size_t{2});
        QCOMPARE(windows[0].window, std::string("fake.week"));
        QVERIFY(!windows[0].read && !windows[0].active && windows[0].onUse);
        QCOMPARE(windows[0].percent, 0.0);
        QVERIFY(windows[1].read && windows[1].active && !windows[1].onUse);
        QCOMPARE(windows[1].percent, 40.0);
        QCOMPARE(windows[1].resetsAt, now + Hour);
        QCOMPARE(windows[1].length, Day);
        DispatchDecision ok;
        ok.fresh = true;
        const CandidateState state =
            knownCandidate({"x", "fake", "personal", "big", CandidateTier::Subscription}, 0, ok, windows);
        QVERIFY(state.coldStart && state.fresh());
        QCOMPARE(state.longest, std::string("fake.week"));
        QCOMPARE(state.headroom.value_or(-1), 60.0);
        QVERIFY(!state.spillover);

        // Without a group, only the windows of every model.
        windows = candidateWindows(report, "", &pool);
        QCOMPARE(windows.size(), std::size_t{1});
        QCOMPARE(windows[0].window, std::string("fake.week"));
        // Only the scheduled window keeps running after a reset.
        pool.windows = {readWindow("fake.week", 0, now - Hour, now - Day),
                        readWindow("fake.day", 0, now - Day, now - (2 * Day))};
        windows = candidateWindows(report, "big", &pool);
        QVERIFY(!windows[0].active);
        QCOMPARE(windows[0].resetsAt, std::int64_t{0});
        QCOMPARE(windows[1].resetsAt, now + Day);
        windows = candidateWindows(report, "big", nullptr);
        QVERIFY(std::none_of(windows.cbegin(), windows.cend(), [](const SelectWindow &w) { return w.read; }));
        ok.fresh = false;
        QVERIFY(
            !knownCandidate({"x", "fake", "personal", "big", CandidateTier::Subscription}, 0, ok, windows).headroom);
    }

    // The hub ranks each candidate by its own check over every machine's
    // usage: an account it has no report of may start (stale), overflow
    // after the subscriptions, and budgets it can't read answer nothing.
    void theFleetSelectsAnAccount() {
        DispatchFleet f;
        FleetReports::SelectQuestion question;
        question.project = "shop";
        question.candidates = {{"unseen", "fake", "main", "", CandidateTier::Subscription},
                               {"api", "metered", "default", "", CandidateTier::Overflow},
                               {"personal", "fake", "personal", "", CandidateTier::Subscription},
                               {"nope", "nope", "x", "", CandidateTier::Subscription}};
        FleetReports::SelectAnswer answer = f.fleet.select(question);
        QVERIFY(answer.problem == FleetReports::Problem::None);
        QVERIFY((rankedIds(answer.ranked) == std::vector<std::string>{"personal", "unseen", "nope", "api"}));
        QVERIFY(answer.selection.allow && answer.selection.fresh);
        QVERIFY(answer.selection.verdict == BudgetVerdict::Near);
        const CandidateState &personal = answer.ranked.front();
        QVERIFY(personal.known);
        QCOMPARE(personal.headroom.value_or(-1), 40.0);
        QCOMPARE(personal.resetsAt, DispatchFleet::Now + Day);
        QCOMPARE(personal.windows.size(), std::size_t{2});
        QVERIFY(personal.windows[1].active && !personal.windows[1].read);

        // blog is over its budget there: the unknown accounts fail open first.
        question.project = "blog";
        answer = f.fleet.select(question);
        QVERIFY((rankedIds(answer.ranked) == std::vector<std::string>{"unseen", "nope", "api", "personal"}));
        QVERIFY(answer.selection.allow && !answer.selection.fresh);
        question.candidates = {question.candidates[2]};
        answer = f.fleet.select(question);
        QVERIFY(!answer.selection.allow);
        QVERIFY(answer.selection.verdict == BudgetVerdict::Over);
        QCOMPARE(answer.selection.resetsAt, DispatchFleet::Now + Day);
        question.priority = Priority::High;
        QVERIFY(f.fleet.select(question).selection.allow);

        f.budgets.failure = "broken";
        answer = f.fleet.select(question);
        QVERIFY(answer.problem == FleetReports::Problem::NoBudgets);
        QVERIFY(answer.ranked.empty());
    }

    // Budget and select read only what they need of a busy hub, and answer as
    // the full reports of the same database do: whatever the project's usage
    // was, and wherever its sessions ran.
    void aBusyHubRoutesAsItsFullReportsSay_data() {
        QTest::addColumn<bool>("onUse");
        QTest::newRow("scheduled weeks") << false;
        QTest::newRow("weeks that start on use") << true;
    }
    void aBusyHubRoutesAsItsFullReportsSay() {
        QFETCH(const bool, onUse);
        const QTemporaryDir dir;
        const QString path = dir.filePath("hub.db");
        QVERIFY(BusyFleet::fill(path, 12000, 240));
        // Reports save fits and shares, so each side has the same database to itself.
        QVERIFY(QFile::copy(path, dir.filePath("full.db")));
        const BusyReports full(dir.filePath("full.db"), onUse);
        const BusyReports routed(path, onUse);
        const std::vector<const char *> projects{"",           "proj-1",       "proj-2",
                                                 "proj-3",  // used now; proj-1 has old-name merged into it
                                                 "archive",    "mono",         "forge/me/keyed",  // not in two months
                                                 "proj-3/sub", "mono/app",     "mono//app/",      // in one of those
                                                 "old-name",   "old-name/sub", "forge/me/keyed/sub",
                                                 "nowhere",    "nowhere/sub"};
        const std::array strategies{SelectStrategy::DrainSoonestReset, SelectStrategy::Sequential,
                                    SelectStrategy::Balance};
        std::size_t asked = 0;
        std::set<std::string> verdicts;
        for (const char *project : projects) {
            for (const char *account : {"personal", "work", "spare", "idle"})
                for (const Priority priority : {Priority::Low, Priority::Normal}) {
                    const FleetReports::BudgetQuestion question{"fake", account, project, priority, "big"};
                    const FleetReports::BudgetAnswer answer = routed.fleet.budget(question);
                    QVERIFY(answer.problem == FleetReports::Problem::None);
                    FleetReports::BudgetAnswer expected;
                    expected.question = question;
                    expected.decision = full.decide(question);
                    QCOMPARE(QJsonDocument(budgetJson(answer)).toJson(), QJsonDocument(budgetJson(expected)).toJson());
                    verdicts.emplace(verdictName(answer.decision.verdict));
                }
            // Every way to rank them, on the first projects; on the others, one each.
            const bool all = asked < 3;
            for (std::size_t way = all ? 0 : asked % 6; way < (all ? 6 : (asked % 6) + 1); ++way) {
                FleetReports::SelectQuestion question;
                question.project = project;
                question.options = {strategies.at(way / 2), way % 2 == 0};
                question.candidates = BusyFleet::candidates();
                const FleetReports::SelectAnswer answer = routed.fleet.select(question);
                QCOMPARE(QJsonDocument(selectJson(question, answer)).toJson(),
                         QJsonDocument(selectJson(question, full.select(question))).toJson());
            }
            ++asked;
        }
        // The comparison covers more than work that is within budget.
        QVERIFY(verdicts.count("ok") == 1 && verdicts.count("over") == 1 && verdicts.count("reserve") == 1);
    }

    // The status keeps every project's totals over all time: the accounts'
    // add up to all the hub has, projects not used for months included.
    void aBusyHubsStatusCountsAllTime() {
        const QTemporaryDir dir;
        const QString path = dir.filePath("hub.db");
        QVERIFY(BusyFleet::fill(path, 12000, 240));
        const BusyReports f(path);
        std::map<std::string, std::int64_t> tokens;
        std::map<std::string, std::int64_t> last;
        for (const char *account : {"personal", "work", "spare"}) {
            const Report report = f.fleet.status("fake", account).report.value_or(Report());
            for (const ProjectUsage &project : report.projects) {
                tokens[project.path] += project.total.total();
                last[project.path] = std::max(last[project.path], project.lastActive);
            }
        }
        std::map<std::string, std::int64_t> expected;
        std::map<std::string, std::int64_t> expectedLast;
        for (const ProjectTotal &total : f.hub.projectTotals("fake")) {
            const std::string project = f.budgets.stored.resolve(total.project);
            expected[project] += total.tokens.total();
            expectedLast[project] = std::max(expectedLast[project], total.lastActive);
        }
        QVERIFY(expected.at("archive") > 0 && expected.at("forge/me/keyed") > 0);
        QVERIFY(tokens == expected);
        QVERIFY(last == expectedLast);
    }

    // A dispatcher's question holds the hub's one thread, health checks
    // included, so it never takes seconds, with a new fit or without. The
    // limit is far above what it takes, for slow machines, and further still
    // under the sanitizers.
    void aBusyHubAnswersADispatcherQuickly() {
        const QTemporaryDir dir;
        const QString path = dir.filePath("hub.db");
        QVERIFY(BusyFleet::fill(path, 100000, 4320));
        const BusyReports f(path);
        const qint64 limit = qEnvironmentVariableIsSet("ALLOT_SANITIZE") ? 60000 : 2000;
        FleetReports::SelectQuestion question;
        question.project = "proj-3";
        question.candidates = BusyFleet::candidates();
        for (const char *run : {"first", "again"}) {
            QElapsedTimer timer;
            timer.start();
            QCOMPARE(f.fleet.select(question).ranked.size(), question.candidates.size());
            const qint64 select = timer.restart();
            QVERIFY(f.fleet.budget({"fake", "work", "proj-3", Priority::Normal, ""}).problem
                    == FleetReports::Problem::None);
            const qint64 budget = timer.elapsed();
            QVERIFY2(select < limit && budget < limit,
                     qPrintable(QStringLiteral("%1: select %2 ms, budget %3 ms").arg(run).arg(select).arg(budget)));
        }
    }

    // However many accounts are asked about, the hub's rows are read once, and
    // only the status reads the responses of all time.
    void aDispatchersQuestionReadsTheHubOnce() {
        DispatchFleet f;
        FleetReports::SelectQuestion question;
        question.project = "shop";
        question.candidates = {{"1", "fake", "personal", "", CandidateTier::Subscription},
                               {"2", "fake", "main", "", CandidateTier::Subscription},
                               {"3", "fake", "personal", "big", CandidateTier::Subscription}};
        QVERIFY(f.fleet.select(question).problem == FleetReports::Problem::None);
        QCOMPARE(f.hub.sessionReads, 1);
        QCOMPARE(f.hub.readingReads, 1);
        QCOMPARE(f.hub.aliasReads, 1);
        QCOMPARE(f.usage.messageReads, 1);
        QVERIFY(f.usage.earliestRead >= DispatchFleet::Now - (31 * Day));
        // The fits are made: only the running windows are read, and the drift of their resets.
        f.usage.earliestRead = DispatchFleet::Now;
        QVERIFY(f.ask("shop").problem == FleetReports::Problem::None);
        QCOMPARE(f.hub.sessionReads, 2);
        QCOMPARE(f.usage.earliestRead, DispatchFleet::Now + Day - (7 * Day) - (2 * Hour));
        QVERIFY(f.fleet.status("fake", "personal").report.has_value());
        QCOMPARE(f.usage.earliestRead, std::int64_t{0});
        QCOMPARE(f.hub.sessionReads, 3);
        QCOMPARE(f.usage.messageReads, 3);
    }

    // The hub's accounts of each session are the ones a walk through all its
    // responses finds, those of one moment by their ids, and those of before
    // the hub knew the machine with an unnamed one's.
    void aSessionsAccountsAreWhereItsResponsesChange() {
        const QTemporaryDir dir;
        SqliteStore store(dir.filePath("hub.db"));
        const SqliteHub hub(store);
        QSqlQuery q(store.db());
        QVERIFY(q.exec("INSERT INTO messages(provider, id, ts, project, session, account, machine) VALUES"
                       " ('p', 'a1', 10, 'x', 's', 'a', 'vm'), ('p', 'a2', 20, 'x', 's', 'b', 'vm'),"
                       " ('p', 'a3', 30, 'x', 's', 'b', 'vm'), ('p', 'a4', 40, 'x', 's', 'a', 'vm'),"
                       " ('p', 'a5', 50, 'x', 's', NULL, 'vm'), ('p', 'a6', 60, 'x', 's', 'a', 'vm'),"
                       " ('p', 'b2', 10, 'x', 't', 'b', 'vm'), ('p', 'b1', 10, 'x', 't', 'a', 'vm'),"
                       " ('p', 'c1', 30, 'x', 'one', 'a', 'vm'), ('p', 'c2', 20, 'x', 'one', 'a', 'vm'),"
                       " ('p', 'd1', 10, 'x', 's', 'c', NULL), ('p', 'd2', 20, 'x', 's', 'd', ''),"
                       " ('p', 'e1', 10, 'x', NULL, 'a', 'vm'), ('other', 'f1', 5, 'x', 's', 'z', 'vm')"));
        std::vector<std::tuple<std::string, std::string, std::int64_t>> found;
        for (const SessionAccount &span : hub.sessionAccounts("p"))
            found.emplace_back(span.session, span.account, span.since);
        const std::vector<std::tuple<std::string, std::string, std::int64_t>> expected{
            {"766D:one", "a", 20}, {"766D:s", "a", 10}, {"766D:s", "b", 20}, {"766D:s", "a", 40},
            {"766D:t", "a", 10},   {"766D:t", "b", 10}, {":s", "c", 10},     {":s", "d", 20}};
        std::vector<std::tuple<std::string, std::string, std::int64_t>> ordered = expected;
        std::stable_sort(ordered.begin(), ordered.end(),
                         [](const auto &a, const auto &b) { return std::get<0>(a) < std::get<0>(b); });
        QVERIFY(found == ordered);
    }

    // A pool whose windows have reset since its stale reading counts as fresh
    // at 0%: it is allowed, and sequential picks it before a fresh pool.
    void theFleetCountsAResetPoolAsFresh() {
        DispatchFleet f;
        for (const char *window : {"fake.week", "fake.day"}) {
            Reading r = f.level;
            r.account = "work";
            r.window = window;
            r.percent = 100;
            r.ts = DispatchFleet::Now - (8 * Hour);
            r.resetsAt = DispatchFleet::Now - Hour;
            f.hub.latest.push_back(r);
        }
        const FleetReports::BudgetAnswer answer = f.ask("shop", Priority::Normal, "work");
        QVERIFY(answer.problem == FleetReports::Problem::None);
        QVERIFY(answer.decision.allow && answer.decision.fresh);
        QVERIFY(answer.decision.verdict == BudgetVerdict::Ok);

        FleetReports::SelectQuestion question;
        question.project = "shop";
        question.options.strategy = SelectStrategy::Sequential;
        question.candidates = {{"work", "fake", "work", "", CandidateTier::Subscription},
                               {"personal", "fake", "personal", "", CandidateTier::Subscription}};
        const FleetReports::SelectAnswer chosen = f.fleet.select(question);
        QCOMPARE(chosen.ranked.front().candidate.id, std::string("work"));
        QVERIFY(chosen.selection.allow && chosen.selection.fresh);
    }

    void theFleetRanksScheduledWindowsByTheirNextReset() {
        DispatchFleet f;
        const std::int64_t now = DispatchFleet::Now;
        Reading work = f.level;
        work.account = "work";
        work.ts = now - (8 * Hour);
        work.resetsAt = now - Hour;
        f.hub.latest.front().resetsAt = now + (2 * Day);
        f.hub.latest.push_back(work);
        FleetReports::SelectQuestion question;
        question.project = "shop";
        question.options.strategy = SelectStrategy::DrainSoonestReset;
        question.candidates = {{"work", "fake", "work", "", CandidateTier::Subscription},
                               {"personal", "fake", "personal", "", CandidateTier::Subscription}};
        const auto first = f.fleet.select(question);
        QCOMPARE(first.ranked.size(), std::size_t{2});
        QVERIFY(first.ranked.front().fresh() && first.ranked.back().fresh());
        QCOMPARE(first.ranked.front().candidate.id, std::string("personal"));
        QCOMPARE(first.ranked.back().resetsAt, now + (7 * Day) - Hour);

        // Even several weeks later the schedule is known, not sorted last.
        f.hub.latest.back().ts = now - (17 * Day);
        f.hub.latest.back().resetsAt = now - (16 * Day);
        f.hub.latest.front().resetsAt = now + (6 * Day);
        const auto second = f.fleet.select(question);
        QCOMPARE(second.ranked.front().candidate.id, std::string("work"));
        QCOMPARE(second.ranked.front().resetsAt, now + (5 * Day));
    }

    // Over HTTP, a pool that reset since its stale reading is fresh at 0%.
    void theHubAnswersForAPoolThatHasReset() {
        DispatchFleet f;
        for (const char *window : {"fake.week", "fake.day"}) {
            Reading r = f.level;
            r.account = "work";
            r.window = window;
            r.percent = 100;
            r.ts = DispatchFleet::Now - (8 * Hour);
            r.resetsAt = DispatchFleet::Now - Hour;
            f.hub.latest.push_back(r);
        }
        HubService service(f.hub, f.clock);
        const Anyone anyone;
        HubServer server(service, f.fleet, anyone, nullptr);
        HubListen where;
        where.port = 0;
        QString error;
        QVERIFY2(server.listen(where, &error), qPrintable(error));
        auto [status, body] = hubGet(server.port(), "/v1/budget?provider=fake&account=work&project=shop");
        QCOMPARE(status, QByteArray("HTTP/1.1 200 OK"));
        QCOMPARE(body.value("allow").toBool(), true);
        QCOMPARE(body.value("fresh").toBool(), true);
        QCOMPARE(body.value("verdict").toString(), QString("ok"));
        std::tie(status, body) = hubPost(server.port(), "/v1/select", R"({"project": "shop", "strategy": "sequential",
            "candidates": [{"id": "work", "provider": "fake", "account": "work"},
                           {"id": "personal", "provider": "fake", "account": "personal"}]})");
        QCOMPARE(body.value("allow").toBool(), true);
        QCOMPARE(body.value("selected").toObject().value("id").toString(), QString("work"));
        QCOMPARE(body.value("fresh").toBool(), true);
    }

    // POST /v1/select takes Hive's candidates (under "allot", other fields
    // ignored) or a dispatcher's own (at the top level), refuses a request
    // that isn't one, and counts every answer.
    void theHubAnswersTheSelection() {
        DispatchFleet f;
        HubService service(f.hub, f.clock);
        HubMetrics metrics;
        const Anyone anyone;
        HubServer server(service, f.fleet, anyone, &metrics);
        HubListen where;
        where.port = 0;
        QString error;
        QVERIFY2(server.listen(where, &error), qPrintable(error));
        const auto post = [&server](const QByteArray &body) { return hubPost(server.port(), "/v1/select", body); };

        auto [status, body] = post(R"({"project": "shop", "candidates": [
            {"id": "api:m", "tier": "api", "allot": {"provider": "metered", "account": "default"}},
            {"id": "unseen:m", "profile": "x", "credential_source": "vault",
             "allot": {"provider": "fake", "account": "main", "group": "", "extra": 1}},
            {"id": "personal:m", "provider": "fake", "account": "personal"}]})");
        QCOMPARE(status, QByteArray("HTTP/1.1 200 OK"));
        QCOMPARE(body.value("allow").toBool(), true);
        const QJsonObject selected = body.value("selected").toObject();
        QCOMPARE(selected.value("id").toString(), QString("personal:m"));
        QCOMPARE(selected.value("provider").toString(), QString("fake"));
        QCOMPARE(selected.value("account").toString(), QString("personal"));
        QCOMPARE(selected.value("group").toString(), QString(""));
        QCOMPARE(selected.value("tier").toString(), QString("subscription"));
        QCOMPARE(body.value("verdict").toString(), QString("near"));
        QCOMPARE(body.value("fresh").toBool(), true);
        QCOMPARE(body.value("stale").toBool(), false);
        QVERIFY(body.value("resetsAt").isNull());
        QVERIFY2(body.value("reason").toString().startsWith("drain_soonest_reset: fake.week resets soonest (40% left)"),
                 qPrintable(body.value("reason").toString()));
        const QJsonArray ranked = body.value("ranked").toArray();
        QCOMPARE(ranked.size(), 3);
        const QJsonObject first = ranked.at(0).toObject();
        QCOMPARE(first.value("headroom").toDouble(), 40.0);
        QCOMPARE(first.value("resetsAt").toInteger(), DispatchFleet::Now + Day);
        QCOMPARE(first.value("windows").toArray().at(0).toObject().value("window").toString(), QString("fake.week"));
        QCOMPARE(first.value("windows").toArray().at(0).toObject().value("percent").toDouble(), 60.0);
        QCOMPARE(first.value("windows").toArray().at(0).toObject().value("active").toBool(), true);
        const QJsonObject unseen = ranked.at(1).toObject();
        QCOMPARE(unseen.value("id").toString(), QString("unseen:m"));
        QCOMPARE(unseen.value("allow").toBool(), true);
        QCOMPARE(unseen.value("verdict").toString(), QString("ok"));
        QCOMPARE(unseen.value("stale").toBool(), true);
        QVERIFY(unseen.value("headroom").isNull());
        QVERIFY(unseen.value("windows").toArray().isEmpty());
        const QJsonObject api = ranked.at(2).toObject();
        QCOMPARE(api.value("tier").toString(), QString("overflow"));
        QCOMPARE(api.value("fresh").toBool(), true);
        QVERIFY(api.value("headroom").isNull());

        // None may start: no selection, and when one may.
        std::tie(status, body) = post(R"({"project": "blog", "priority": "low", "strategy": "balance",
            "candidates": [{"id": "p", "allot": {"provider": "fake", "account": "personal"}}]})");
        QCOMPARE(status, QByteArray("HTTP/1.1 200 OK"));
        QCOMPARE(body.value("allow").toBool(), false);
        QVERIFY(body.value("selected").isNull());
        QCOMPARE(body.value("verdict").toString(), QString("over"));
        QCOMPARE(body.value("resetsAt").toInteger(), DispatchFleet::Now + Day);
        QVERIFY2(body.value("reason").toString().startsWith("no candidate may start"),
                 qPrintable(body.value("reason").toString()));

        const QByteArray one = R"("candidates": [{"id": "p", "provider": "fake", "account": "personal"}])";
        for (const QByteArray &bad :
             {QByteArray("nope"), QByteArray("[]"), QByteArray("{}"), QByteArray(R"({"candidates": []})"),
              QByteArray(R"({"candidates": {}})"), R"({"priority": "urgent", )" + one + "}",
              R"({"strategy": "drain", )" + one + "}", R"({"avoid_cold_start": "yes", )" + one + "}",
              R"({"project": 5, )" + one + "}",
              QByteArray(R"({"candidates": [{"provider": "fake", "account": "personal"}]})"),
              QByteArray(R"({"candidates": [{"id": "p", "allot": {"provider": "fake"}}]})"),
              QByteArray(R"({"candidates": [{"id": "p", "provider": "fake", "account": 3}]})"),
              QByteArray(R"({"candidates": [{"id": "p", "tier": "free", "provider": "fake", "account": "a"}]})"),
              QByteArray(R"({"candidates": ["p"]})")})
            QVERIFY2(post(bad).first == QByteArray("HTTP/1.1 400 Bad Request"), bad.constData());
        QCOMPARE(post(R"({"avoid_cold_start": false, "strategy": "sequential", )" + one + "}").first,
                 QByteArray("HTTP/1.1 200 OK"));

        f.budgets.failure = "broken";
        QCOMPARE(post("{" + one + "}").first, QByteArray("HTTP/1.1 503 Service Unavailable"));

        // Nobody it doesn't know may ask.
        const Nobody nobody;
        HubServer closed(service, f.fleet, nobody, &metrics);
        QVERIFY2(closed.listen(where, &error), qPrintable(error));
        QCOMPARE(hubPost(closed.port(), "/v1/select", "{" + one + "}").first, QByteArray("HTTP/1.1 401 Unauthorized"));

        const QByteArrayList lines = metrics.text(service.pools(), true, false).split('\n');
        for (const char *line : {R"(allot_hub_requests_total{route="/v1/select",status="200"} 3)",
                                 R"(allot_hub_requests_total{route="/v1/select",status="400"} 14)",
                                 R"(allot_hub_requests_total{route="/v1/select",status="503"} 1)",
                                 R"(allot_hub_requests_total{route="/v1/select",status="401"} 1)"})
            QVERIFY2(lines.contains(line), line);
    }

    // The fleet's status: the hub's answer while it can be reached, the last
    // one (stale, with why) while it can't, nothing when there never was one.
    void fleetStatusFallsBackOnTheLastAnswer() {
        const FakeProvider provider;
        const std::string id = provider.info().id;
        FakeFleetSource hub;
        FakeFleetCache cache;
        FakeClock clock(1000);
        FleetViewService fleet(hub, cache, clock);

        hub.kind = FleetFetch::Kind::Unreachable;
        FleetViewService::View view = fleet.status(id, "work", FleetReadPolicy::ForceLive);
        QVERIFY(!view.ok);
        QVERIFY(!view.stale);
        QCOMPARE(view.error, std::string("down"));

        hub.kind = FleetFetch::Kind::Ok;
        hub.statuses[{id, "work"}] = R"({"n":1})";
        view = fleet.status(id, "work", FleetReadPolicy::ForceLive);
        QVERIFY(view.ok);
        QVERIFY(!view.stale);
        QCOMPARE(view.fetchedAt, std::int64_t{1000});
        QCOMPARE(view.payload, std::string(R"({"n":1})"));
        const std::optional<FleetCached> first = cache.loadStatus(id, "work");
        QVERIFY(first.has_value());
        QCOMPARE(first.value_or(FleetCached()).payload, std::string(R"({"n":1})"));

        clock.set(5000);
        hub.kind = FleetFetch::Kind::Unreachable;
        view = fleet.status(id, "work", FleetReadPolicy::ForceLive);
        QVERIFY(view.ok);
        QVERIFY(view.stale);
        QCOMPARE(view.fetchedAt, std::int64_t{1000});
        QCOMPARE(view.payload, std::string(R"({"n":1})"));
        QCOMPARE(view.error, std::string("down"));
        QVERIFY(!fleet.status(id, "other", FleetReadPolicy::ForceLive).ok);

        // Back again: the new answer replaces the one kept.
        hub.kind = FleetFetch::Kind::Ok;
        hub.statuses[{id, "work"}] = R"({"n":2})";
        view = fleet.status(id, "work", FleetReadPolicy::ForceLive);
        QVERIFY(!view.stale);
        QCOMPARE(view.fetchedAt, std::int64_t{5000});
        const std::optional<FleetCached> saved = cache.loadStatus(id, "work");
        QVERIFY(saved.has_value());
        const FleetCached kept = saved.value_or(FleetCached());
        QCOMPARE(kept.fetchedAt, std::int64_t{5000});
        QCOMPARE(kept.payload, std::string(R"({"n":2})"));

        // A refusal is the hub's answer: nothing stands in for it.
        hub.kind = FleetFetch::Kind::Refused;
        hub.error = "forbidden";
        view = fleet.status(id, "work", FleetReadPolicy::ForceLive);
        QVERIFY(!view.ok);
        QCOMPARE(view.error, std::string("forbidden"));
    }

    // The fleet's accounts of a provider come from its pools, and from the
    // last list read while the hub can't be reached.
    void fleetAccountsComeFromThePools() {
        const FakeProvider provider;
        const std::string id = provider.info().id;
        FakeFleetSource hub;
        FakeFleetCache cache;
        FakeClock clock(2000);
        FleetViewService fleet(hub, cache, clock);

        hub.kind = FleetFetch::Kind::Unreachable;
        QVERIFY(!fleet.accounts(id, FleetReadPolicy::ForceLive).ok);

        hub.kind = FleetFetch::Kind::Ok;
        hub.poolRefs = {{id + "-a", id, "a"}, {"other-x", "other", "x"}, {id + "-b", id, "b"}};
        FleetViewService::Accounts accounts = fleet.accounts(id, FleetReadPolicy::ForceLive);
        QVERIFY(accounts.ok);
        QVERIFY(!accounts.stale);
        QCOMPARE(accounts.accounts, (std::vector<std::string>{"a", "b"}));
        QCOMPARE(accounts.fetchedAt, std::int64_t{2000});

        clock.set(9000);
        hub.kind = FleetFetch::Kind::Unreachable;
        accounts = fleet.accounts(id, FleetReadPolicy::ForceLive);
        QVERIFY(accounts.ok);
        QVERIFY(accounts.stale);
        QCOMPARE(accounts.fetchedAt, std::int64_t{2000});
        QCOMPARE(accounts.accounts, (std::vector<std::string>{"a", "b"}));
        QVERIFY(fleet.accounts("other", FleetReadPolicy::ForceLive).accounts == std::vector<std::string>{"x"});

        QCOMPARE(FleetViewService::pick(accounts.accounts, "b"), std::string("b"));
        QCOMPARE(FleetViewService::pick(accounts.accounts, "zz"), std::string("a"));
        QCOMPARE(FleetViewService::pick({}, "a"), std::string());
    }

    // An answer read moments ago is shown again without asking the hub, and
    // CacheOnly never asks it, however old the answer.
    void fleetViewServesFreshCacheWithoutNetwork() {
        FakeFleetSource hub;
        FakeFleetCache cache;
        FakeClock clock(100000);
        FleetViewService fleet(hub, cache, clock);

        // Nothing kept: CacheOnly has no answer, and doesn't go looking.
        QVERIFY(!fleet.status("fake", "a", FleetReadPolicy::CacheOnly).ok);
        QVERIFY(!fleet.accounts("fake", FleetReadPolicy::CacheOnly).ok);
        QCOMPARE(hub.asked(), 0);

        cache.pools = FleetCached{"{}", {{"fake-a", "fake", "a"}, {"fake-b", "fake", "b"}}, 100000};
        cache.statuses[{"fake", "a"}] = {R"({"n":1})", {}, 100000};
        for (const std::int64_t now : {100000, 144999}) {
            clock.set(now);
            for (const FleetReadPolicy policy : {FleetReadPolicy::PreferFresh, FleetReadPolicy::CacheOnly}) {
                const FleetViewService::View view = fleet.status("fake", "a", policy);
                QVERIFY(view.ok);
                QVERIFY(!view.stale);
                QCOMPARE(view.fetchedAt, std::int64_t{100000});
                QCOMPARE(view.payload, std::string(R"({"n":1})"));
                const FleetViewService::Accounts accounts = fleet.accounts("fake", policy);
                QVERIFY(accounts.ok);
                QVERIFY(!accounts.stale);
                QCOMPARE(accounts.fetchedAt, std::int64_t{100000});
                QCOMPARE(accounts.accounts, (std::vector<std::string>{"a", "b"}));
            }
        }
        // PreferFresh is what a read does unless told otherwise.
        QVERIFY(fleet.status("fake", "a").ok);
        QVERIFY(fleet.accounts("fake").ok);

        // No longer fresh, or from the future: CacheOnly still shows it, as stale.
        for (const std::int64_t now : {145000, 99999}) {
            clock.set(now);
            const FleetViewService::View view = fleet.status("fake", "a", FleetReadPolicy::CacheOnly);
            QVERIFY(view.ok);
            QVERIFY(view.stale);
            const FleetViewService::Accounts accounts = fleet.accounts("fake", FleetReadPolicy::CacheOnly);
            QVERIFY(accounts.ok);
            QVERIFY(accounts.stale);
        }
        QCOMPARE(hub.asked(), 0);
    }

    // Past its time, or from the future, a kept answer is read again; ForceLive
    // reads it again anyway. It stands in for an unreachable hub, never a refusal.
    void fleetViewRefreshesWhenExpiredOrForced() {
        FakeFleetSource hub;
        hub.poolRefs = {{"fake-new", "fake", "new"}};
        hub.statuses[{"fake", "a"}] = R"({"n":2})";
        FakeFleetCache cache;
        FakeClock clock;
        FleetViewService fleet(hub, cache, clock);
        const auto keepOld = [&cache] {
            cache.pools = FleetCached{"{}", {{"fake-a", "fake", "a"}}, 100000};
            cache.statuses[{"fake", "a"}] = {R"({"n":1})", {}, 100000};
        };
        struct Case {
            std::int64_t now;
            FleetReadPolicy policy;
        };
        for (const Case &each : {Case{145000, FleetReadPolicy::PreferFresh}, Case{99999, FleetReadPolicy::PreferFresh},
                                 Case{100001, FleetReadPolicy::ForceLive}}) {
            clock.set(each.now);
            hub.poolsAsked = hub.statusAsked = 0;

            keepOld();
            hub.kind = FleetFetch::Kind::Ok;
            FleetViewService::View view = fleet.status("fake", "a", each.policy);
            QVERIFY(view.ok);
            QVERIFY(!view.stale);
            QCOMPARE(view.fetchedAt, each.now);
            QCOMPARE(view.payload, std::string(R"({"n":2})"));
            FleetViewService::Accounts accounts = fleet.accounts("fake", each.policy);
            QVERIFY(!accounts.stale);
            QCOMPARE(accounts.fetchedAt, each.now);
            QCOMPARE(accounts.accounts, std::vector<std::string>{"new"});

            keepOld();
            hub.kind = FleetFetch::Kind::Unreachable;
            view = fleet.status("fake", "a", each.policy);
            QVERIFY(view.ok);
            QVERIFY(view.stale);
            QCOMPARE(view.payload, std::string(R"({"n":1})"));
            QCOMPARE(view.error, std::string("down"));
            accounts = fleet.accounts("fake", each.policy);
            QVERIFY(accounts.ok);
            QVERIFY(accounts.stale);
            QCOMPARE(accounts.accounts, std::vector<std::string>{"a"});

            hub.kind = FleetFetch::Kind::Refused;
            view = fleet.status("fake", "a", each.policy);
            QVERIFY(!view.ok);
            QVERIFY(view.payload.empty());
            QCOMPARE(view.error, std::string("down"));
            accounts = fleet.accounts("fake", each.policy);
            QVERIFY(!accounts.ok);
            QVERIFY(accounts.accounts.empty());

            QCOMPARE(hub.statusAsked, 3);
            QCOMPARE(hub.poolsAsked, 3);
        }

        // How long an answer stays fresh can be set.
        FleetViewService brief(hub, cache, clock, 10);
        hub.kind = FleetFetch::Kind::Ok;
        keepOld();
        clock.set(100010);
        QCOMPARE(brief.status("fake", "a").payload, std::string(R"({"n":2})"));
    }

    // Warming reads the pools once and each account's status once, and an
    // account the hub refuses doesn't keep the others from being read.
    void fleetViewWarmPopulatesAllAccountsFromOnePoolsFetch() {
        FakeFleetSource hub;
        FakeFleetCache cache;
        FakeClock clock(100000);
        FleetViewService fleet(hub, cache, clock);
        hub.poolRefs = {{"fake-a", "fake", "a"},   {"fake-a2", "fake", "a"}, {"fake-b", "fake", "b"},
                        {"other-a", "other", "a"}, {"nobody", "fake", ""},   {"nothing", "", "a"}};
        hub.statuses = {{{"fake", "a"}, "1"}, {{"fake", "b"}, "2"}, {{"other", "a"}, "3"}};

        // Fresh answers are read again all the same.
        for (const std::int64_t now : {100000, 100001}) {
            clock.set(now);
            hub.poolsAsked = hub.statusAsked = 0;
            const FleetViewService::Warmed warmed = fleet.warm();
            QCOMPARE(warmed.error, std::string());
            QCOMPARE(warmed.accounts, std::size_t{3});
            QCOMPARE(warmed.failed, std::size_t{0});
            QCOMPARE(hub.poolsAsked, 1);
            QCOMPARE(hub.statusAsked, 3);
            QCOMPARE(cache.pools.value_or(FleetCached()).fetchedAt, now);
            QCOMPARE(cache.statuses.size(), std::size_t{3});
            for (const auto &[account, kept] : cache.statuses) {
                QCOMPARE(kept.payload, hub.statuses[account]);
                QCOMPARE(kept.fetchedAt, now);
            }
        }
        // What was read is there for the next reads.
        QCOMPARE(fleet.status("other", "a").payload, std::string("3"));
        QCOMPARE(fleet.accounts("fake").accounts, (std::vector<std::string>{"a", "b"}));
        QCOMPARE(hub.asked(), 4);

        hub.statuses.erase({"fake", "a"});
        clock.set(100002);
        FleetViewService::Warmed warmed = fleet.warm();
        QCOMPARE(warmed.failed, std::size_t{1});
        QCOMPARE(warmed.error, std::string("1 of 3 fleet accounts not read, first fake/a: no such account"));
        QCOMPARE((cache.statuses[{"fake", "b"}].fetchedAt), std::int64_t{100002});
        QCOMPARE((cache.statuses[{"other", "a"}].fetchedAt), std::int64_t{100002});

        // Without the pools there is nothing to go through, and what was kept stays.
        hub.kind = FleetFetch::Kind::Unreachable;
        hub.poolsAsked = hub.statusAsked = 0;
        warmed = fleet.warm();
        QCOMPARE(warmed.error, std::string("down"));
        QCOMPARE(hub.asked(), 1);
        QCOMPARE(cache.pools.value_or(FleetCached()).fetchedAt, std::int64_t{100002});
    }

    // A machine without a database: what the scan finds goes straight to the
    // hub, under its one account and project, and the cursor follows the hub.
    void relayingSendsRecordsAndResumes() {
        const QTemporaryDir dir;
        const std::string projects = toStd(dir.filePath("projects"));
        const QString file = dir.filePath("projects/-work-app/s1.jsonl");
        write(file, assistantLine("msg_a", "2026-11-27T10:00:00.000Z", 100)
                        + assistantLine("msg_b", "2026-11-27T10:01:00.000Z", 50)
                        + assistantLine("msg_c", "2026-11-27T10:02:00.000Z", 7));
        Scanner scanner(projects);
        FakeCursorStore cursors;
        FakeHubClient hub;
        RelayService relay({"p", "agent-1", "work", "shop", 2}, scanner, cursors, hub);

        hub.down = true;
        QCOMPARE(relay.relay().reason, std::string("down"));
        QVERIFY(cursors.cursors.empty());

        hub.down = false;
        const RelayService::Report report = relay.relay();
        QVERIFY(report.problem == RelayService::Problem::None);
        QCOMPARE(report.messages, 3);
        QCOMPARE(hub.sent.size(), std::size_t{2});  // two to a batch
        for (const IngestBatch &batch : hub.sent) {
            QCOMPARE(batch.machine, std::string("agent-1"));
            for (const PushedMessage &pushed : batch.messages) {
                QCOMPARE(pushed.provider, std::string("p"));
                QCOMPARE(pushed.account, std::string("work"));
                QCOMPARE(pushed.message.project, std::string("shop"));
            }
        }
        QCOMPARE(cursors.cursors.at("p").projects.at("-work-app"), std::string("/work/app"));

        // Only what was added goes next time.
        hub.sent.clear();
        QCOMPARE(relay.relay().messages, 0);
        QVERIFY(hub.sent.empty());
        write(file, assistantLine("msg_d", "2026-11-27T10:03:00.000Z", 1), true);
        QCOMPARE(relay.relay().messages, 1);
        QCOMPARE(hub.sent.front().messages.front().message.id, std::string("msg_d"));

        // A cursor that can't be kept is an error, and the same is sent again.
        write(file, assistantLine("msg_e", "2026-11-27T10:04:00.000Z", 1), true);
        cursors.broken = true;
        QVERIFY(relay.relay().problem == RelayService::Problem::NotKept);
        cursors.broken = false;
        QCOMPARE(relay.relay().messages, 1);
    }

    // The one run a source is known to be of goes on each response, unless the
    // source's records say it themselves: then each has its own, or none.
    void relayingSaysWhichRunUsedIt() {
        const auto message = [](const std::string &id) { return Message{id, 1, "/w", {}, {}, {}, {}}; };
        const auto run = [](const std::string &id) {
            UsageAttribution of;
            of.flowWorkerRunId = id;
            return of;
        };
        ScanBatch silent;
        silent.path = "silent";
        silent.messages = {message("a"), message("b")};
        ScanBatch telling;
        telling.path = "telling";
        // "c" is written twice; its last copy counts, with that copy's run.
        telling.messages = {message("c"), message("old"), message("c"), message("d")};
        telling.attributions = {run("run_1"), {}, run("run_2"), run("run_3")};
        FakeUsageSource source;
        source.pending = {silent, telling};
        FakeCursorStore cursors;
        FakeHubClient hub;
        RelayService::Setup setup{"p", "agent-1", "work", "shop"};
        setup.attribution = run("told");
        QCOMPARE(RelayService(setup, source, cursors, hub).relay().messages, 5);
        std::vector<std::pair<std::string, std::string>> sent;
        for (const IngestBatch &batch : hub.sent)
            for (const PushedMessage &pushed : batch.messages)
                sent.emplace_back(pushed.message.id, pushed.attribution.flowWorkerRunId);
        QCOMPARE(sent, (std::vector<std::pair<std::string, std::string>>{
                           {"a", "told"}, {"b", "told"}, {"old", ""}, {"c", "run_2"}, {"d", "run_3"}}));
    }

    // A hub that gives up part-way through a long transcript: the next push goes
    // on from there. A response written twice goes once, as it was last.
    void relayingKeepsWhatGotThrough() {
        const QTemporaryDir dir;
        write(dir.filePath("projects/-work-app/s1.jsonl"), assistantLine("msg_a", "2026-11-27T10:00:00.000Z", 1)
                                                               + assistantLine("msg_a", "2026-11-27T10:00:00.000Z", 100)
                                                               + assistantLine("msg_b", "2026-11-27T10:01:00.000Z", 50)
                                                               + assistantLine("msg_c", "2026-11-27T10:02:00.000Z", 7));
        Scanner scanner(toStd(dir.filePath("projects")));
        FakeCursorStore cursors;
        FakeHubClient hub;
        RelayService relay({"p", "agent-1", "work", "shop", 1}, scanner, cursors, hub);

        hub.most = 2;
        const RelayService::Report cut = relay.relay();
        QVERIFY(cut.problem == RelayService::Problem::Refused);
        QCOMPARE(cut.reason, std::string("down"));
        QCOMPARE(cut.messages, 2);
        QCOMPARE(hub.sent.front().messages.front().message.id, std::string("msg_a"));
        QCOMPARE(hub.sent.front().messages.front().message.tokens.output, std::int64_t{100});

        hub.most = 3;
        const RelayService::Report rest = relay.relay();
        QVERIFY(rest.problem == RelayService::Problem::None);
        QCOMPARE(rest.messages, 1);
        QCOMPARE(hub.sent.back().messages.front().message.id, std::string("msg_c"));
    }

    // Records that are there but can't be read aren't "everything sent".
    void relayingReportsWhatItCannotRead() {
        const QTemporaryDir dir;
        write(dir.filePath("projects"), "a file where the folder should be");
        Scanner scanner(toStd(dir.filePath("projects")));
        FakeCursorStore cursors;
        FakeHubClient hub;
        RelayService relay({"p", "agent-1", "work", "shop", 2}, scanner, cursors, hub);
        const RelayService::Report report = relay.relay();
        QVERIFY(report.problem == RelayService::Problem::Unread);
        QCOMPARE(report.unread, 1);
    }

    // Out of time between two transcripts: the first is kept, and the next push
    // goes on with the second.
    void relayingStopsWhenTimeIsUp() {
        const QTemporaryDir dir;
        write(dir.filePath("projects/-work-app/s1.jsonl"), assistantLine("msg_a", "2026-11-27T10:00:00.000Z", 1));
        write(dir.filePath("projects/-work-app/s2.jsonl"), assistantLine("msg_b", "2026-11-27T10:01:00.000Z", 1));
        Scanner scanner(toStd(dir.filePath("projects")));
        FakeCursorStore cursors;
        FakeHubClient hub;
        RelayService::Setup setup{"p", "agent-1", "work", "shop"};
        setup.outOfTime = [&hub] { return hub.sent.size() == 1; };
        RelayService relay(setup, scanner, cursors, hub);
        const RelayService::Report cut = relay.relay();
        QVERIFY(cut.problem == RelayService::Problem::OutOfTime);
        QCOMPARE(cut.messages, 1);
        QCOMPARE(cursors.cursors.at("p").positions.size(), std::size_t{1});
        setup.outOfTime = {};
        QCOMPARE(RelayService(setup, scanner, cursors, hub).relay().messages, 1);
        QVERIFY(hub.sent[0].messages[0].message.id != hub.sent[1].messages[0].message.id);
    }

    // Out of time between the requests of one long transcript: what got
    // through is kept, and the next push goes on from there.
    void relayingStopsBetweenRequestsWhenTimeIsUp() {
        const QTemporaryDir dir;
        write(dir.filePath("projects/-work-app/s1.jsonl"), assistantLine("msg_a", "2026-11-27T10:00:00.000Z", 1)
                                                               + assistantLine("msg_b", "2026-11-27T10:01:00.000Z", 1)
                                                               + assistantLine("msg_c", "2026-11-27T10:02:00.000Z", 1));
        Scanner scanner(toStd(dir.filePath("projects")));
        FakeCursorStore cursors;
        FakeHubClient hub;
        RelayService::Setup setup{"p", "agent-1", "work", "shop", 1};
        setup.outOfTime = [&hub] { return hub.sent.size() == 1; };
        const RelayService::Report cut = RelayService(setup, scanner, cursors, hub).relay();
        QVERIFY(cut.problem == RelayService::Problem::OutOfTime);
        QCOMPARE(cut.messages, 1);
        QCOMPARE(hub.sent.size(), std::size_t{1});
        QCOMPARE(cursors.cursors.at("p").positions.size(), std::size_t{1});

        setup.outOfTime = {};
        const RelayService::Report rest = RelayService(setup, scanner, cursors, hub).relay();
        QVERIFY(rest.problem == RelayService::Problem::None);
        QCOMPARE(rest.messages, 2);
        QCOMPARE(hub.sent[1].messages[0].message.id, std::string("msg_b"));
        QCOMPARE(hub.sent[2].messages[0].message.id, std::string("msg_c"));
    }

    // Too little time left for a request: none is made, and it is out of time,
    // not a hub that can't be reached.
    void pushingWithTooLittleTimeLeftSendsNothing() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        HubAccess access;
        access.url = "http://127.0.0.1:" + std::to_string(server.serverPort());
        CurlHubClient hub(access, std::chrono::steady_clock::now() + std::chrono::milliseconds(15));
        IngestBatch batch;
        batch.machine = "agent-1";
        batch.messages.push_back({"p", Message{}, "work"});
        const Outcome outcome = hub.send(batch);
        QVERIFY(!outcome.ok());
        QCOMPARE(outcome.error, std::string("Out of time; the rest goes with the next push"));
        QVERIFY(!server.waitForNewConnection(100));
    }

    // A hub that keeps trickling its answer is cut off too, so the last one can stand in.
    void readingTheFleetEndsThoughTheAnswerTrickles() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QTimer trickle;
        connect(&server, &QTcpServer::newConnection, &server, [&server, &trickle] {
            QTcpSocket *socket = server.nextPendingConnection();
            socket->write("HTTP/1.1 200 OK\r\nContent-Length: 100000\r\n\r\n");
            connect(&trickle, &QTimer::timeout, socket, [socket] { socket->write(" "); });
            trickle.start(std::chrono::milliseconds(50));
        });
        HttpFleetSource source({QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()), "alk_x", {}}, 400);
        QElapsedTimer waited;
        waited.start();
        const FleetFetch fetched = source.pools();
        QVERIFY(fetched.kind == FleetFetch::Kind::Unreachable);
        QVERIFY(fetched.error.find("it took too long to answer") != std::string::npos);
        QVERIFY(waited.elapsed() < 5000);
    }

    // A hub that never answers is given up on, for a read and for a push, without a warning from Qt.
    void aHubThatNeverAnswersIsGivenUpQuietly() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QTest::failOnWarning(QRegularExpression(".*"));
        const HubConnection silent{QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()), "alk_x", {}};
        HttpFleetSource source(silent, 400);
        const FleetFetch fetched = source.pools();
        QVERIFY(fetched.kind == FleetFetch::Kind::Unreachable);
        QVERIFY(fetched.payload.empty());
        HttpHubClient client(silent, 400);
        QVERIFY(!client.send(IngestBatch()).ok());
    }

    // A refusal whose text never arrives is still a refusal: no last answer may stand in for it.
    void aRefusalThatIsCutOffIsStillARefusal() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, &server, [&server] {
            server.nextPendingConnection()->write("HTTP/1.1 403 Forbidden\r\nContent-Length: 100\r\n\r\n{");
        });
        HttpFleetSource source({QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()), "alk_x", {}}, 400);
        const FleetFetch fetched = source.pools();
        QVERIFY(fetched.kind == FleetFetch::Kind::Refused);
        QVERIFY(fetched.error.find("403") != std::string::npos);
    }

    // With a certificate the machine may be left out: the hub names it.
    void relayingMayLeaveTheMachineOut() {
        const QTemporaryDir dir;
        write(dir.filePath("projects/-work-app/s1.jsonl"), assistantLine("msg_a", "2026-11-27T10:00:00.000Z", 1));
        Scanner scanner(toStd(dir.filePath("projects")));
        FakeCursorStore cursors;
        FakeHubClient hub;
        const RelayService::Report report = RelayService({"p", "", "work", "shop"}, scanner, cursors, hub).relay();
        QVERIFY(report.problem == RelayService::Problem::None);
        QCOMPARE(report.messages, 1);
        QCOMPARE(hub.sent.size(), std::size_t{1});
        QVERIFY(hub.sent[0].machine.empty());
    }

    void relayingNeedsAWholeSetup() {
        MismatchedSource source;
        FakeCursorStore cursors;
        FakeHubClient hub;
        const auto relay = [&](const RelayService::Setup &setup) {
            return runForDeath([&] { static_cast<void>(RelayService(setup, source, cursors, hub).relay()); });
        };
        expectAbort(relay({"", "agent-1", "work", "shop"}), "!m_setup.provider.empty()");
        expectAbort(relay({"p", "agent-1", "work", ""}), "!m_setup.project.empty()");
        expectAbort(relay({"p", "agent-1", "work", "shop", 0}), "m_setup.batchSize > 0");
        expectAbort(relay({"p", "agent-1", "", "shop"}), "found.ends.size() == found.messages.size()");
    }

    void readsTheHubsPolicy() {
        const QByteArray text = "{ // who may do what\n"
                                " \"groups\": {\"admin\": [\"alice\", \"ops-*\",],},\n"
                                " \"hive\": [{\"team\": \"*\"}], /* another service's, \"}\" and all */\n"
                                " \"allot\": [\n"
                                "  {\"principals\": [\"group:admin\"], \"capabilities\": [\"*\"]},\n"
                                "  {\"principals\": [\"worker-*\", \"lead\"], \"capabilities\": [\"usage:push\"]},\n"
                                "  {\"principals\": [\"lead\"], \"capabilities\": [\"readings:push\"]}, // last\n"
                                " ],\n}\n";
        QString error;
        const std::optional<HubPolicy> read = parseHubPolicy(text, &error);
        QVERIFY2(read.has_value(), qPrintable(error));
        const HubPolicy policy = read.value_or(HubPolicy());
        QVERIFY(policy.allows("alice", HubAction::Read));
        QVERIFY(policy.allows("ops-1", HubAction::Push));
        QVERIFY(policy.allows("worker-7", HubAction::Push));
        QVERIFY(policy.allows("lead", HubAction::Push));
        QVERIFY(!policy.allows("worker-7", HubAction::Read));
        // Pushing usage is not pushing the plan's readings: those are asked for apart, or with "*".
        QVERIFY(!policy.allows("worker-7", HubAction::PushReadings));
        QVERIFY(policy.allows("lead", HubAction::PushReadings));
        QVERIFY(policy.allows("ops-1", HubAction::PushReadings));
        QVERIFY(!policy.allows("leader", HubAction::Push));
        QVERIFY(!policy.allows("worker", HubAction::Push));
        QVERIFY(!policy.allows("group:admin", HubAction::Read));
        QVERIFY(!policy.allows("", HubAction::Push));
        QVERIFY(!HubPolicy().allows("alice", HubAction::Read));
    }

    // An action that isn't one, asked for or held by a rule, is the program's
    // own mistake: no policy read from a file can hold one.
    void aPolicyKnowsOnlyItsActions() {
        // Parsed at run time, so the analyzer doesn't refuse a cast it can see
        // is out of range.
        const auto raw = static_cast<std::uint8_t>(std::strtoul("255", nullptr, 10));
        const auto unknown = static_cast<HubAction>(raw);
        expectAbort(runForDeath([&] { static_cast<void>(HubPolicy().allows("alice", unknown)); }), "known(action)");
        HubPolicy policy;
        policy.rules = {{{"alice"}, {HubAction::Read, unknown}}};
        expectAbort(runForDeath([&] { static_cast<void>(policy.allows("alice", HubAction::Read)); }),
                    "rule.actions.end(), known");
    }

    // A pace status that isn't one is the program's own mistake.
    void aPaceStatusIsOneOfItsValues() {
        const auto raw = static_cast<std::uint8_t>(std::strtoul("9", nullptr, 10));
        const auto unknown = static_cast<PaceStatus>(raw);
        expectAbort(runForDeath([&] { static_cast<void>(paceStatusName(unknown)); }), "status <= PaceStatus::Critical");
    }

    void refusesAPolicyWithAMistake() {
        const QList<std::pair<QByteArray, QString>> wrong{
            {"", "line 1"},
            {"[]", "object"},
            {"{\n\"allot\": [1 2]}", "line 2"},
            {"{}", "no \"allot\""},
            {R"({"groups": {"a": "alice"}, "allot": []})", "groups.a"},
            {R"({"allot": [{"principals": ["a"]}]})", "allot[0]"},
            {R"({"allot": [{"principals": ["a"], "capabilities": ["usage:write"]}]})", "usage:write"},
            {R"({"allot": [{"principals": ["group:b"], "capabilities": ["*"]}]})", "no group"},
            {R"({"allot": [{"principals": ["a"], "capabilities": ["*"], "team": "*"}]})", "team"},
        };
        for (const auto &[text, reason] : wrong) {
            QString error;
            QVERIFY2(!parseHubPolicy(text, &error), text.constData());
            QVERIFY2(error.contains(reason), qPrintable(error));
        }
        // A comment's marks inside a string are the string's.
        QCOMPARE(plainJson("{\"a\": \"// \\\" /* ,]\",}"), QByteArray("{\"a\": \"// \\\" /* ,]\" }"));
    }

    // A comment that never closes and a comma that follows no value are
    // mistakes, not something to blank out; a comment to the end of the file
    // and a comma after the last value are not.
    void aPolicysCommentsAndCommasAreChecked() {
        for (const QByteArray &right :
             {QByteArray("{\"allot\": []} // the end"), QByteArray("{\"allot\": []} /* the end */"),
              QByteArray(R"({"allot": [{"principals": ["a",], "capabilities": ["*",],},],})"),
              QByteArray(R"({"groups": { }, "allot": [ /* none yet */ ],})")}) {
            QString error;
            QVERIFY2(parseHubPolicy(right, &error).has_value(), qPrintable(right + ": " + error));
        }
        for (const QByteArray &wrong :
             {QByteArray("{\"allot\": []} /*"), QByteArray("{\"allot\": [] /* }"), QByteArray(R"({"allot": [,]})"),
              QByteArray(R"({"allot": [], ,})"), QByteArray(R"({, "allot": []})"),
              QByteArray(R"({"groups": {,}, "allot": []})"), QByteArray(R"({"allot": [ /* none */ , ]})"),
              QByteArray(R"({"allot": [{"principals": ["a",,], "capabilities": ["*"]}]})"),
              QByteArray(R"({"allot":, []})")}) {
            QString error;
            QVERIFY2(!parseHubPolicy(wrong, &error), wrong.constData());
            QVERIFY2(error.contains("line 1"), qPrintable(error));
        }
    }

    // A policy is read on every request, so how large it may be is bounded.
    void aPolicyHasItsBounds() {
        QString error;
        const QByteArray empty = R"({"allot": []})";
        QVERIFY(parseHubPolicy(empty + QByteArray(MaxPolicyBytes - empty.size(), ' '), &error).has_value());
        QVERIFY(!parseHubPolicy(empty + QByteArray(MaxPolicyBytes - empty.size() + 1, ' '), &error));
        QVERIFY2(error.contains("larger than"), qPrintable(error));

        const auto list = [](const QByteArray &item, qsizetype count) {
            QByteArrayList items;
            items.reserve(count);
            for (qsizetype i = 0; i < count; ++i)
                items.append(item);
            return items.join(',');
        };
        const QByteArray rule = R"({"principals": ["a"], "capabilities": ["*"]})";
        QVERIFY(parseHubPolicy("{\"allot\": [" + list(rule, MaxPolicyEntries) + "]}", &error).has_value());
        QVERIFY(!parseHubPolicy("{\"allot\": [" + list(rule, MaxPolicyEntries + 1) + "]}", &error));
        QVERIFY2(error.contains("rules"), qPrintable(error));
        const QByteArray names = "[" + list("\"a\"", MaxPolicyEntries + 1) + "]";
        QVERIFY(!parseHubPolicy(R"({"allot": [{"principals": )" + names + R"(, "capabilities": ["*"]}]})", &error));
        QVERIFY2(error.contains("allot[0]"), qPrintable(error));
        QVERIFY(!parseHubPolicy(R"({"groups": {"g": )" + names + R"(}, "allot": []})", &error));
        QVERIFY2(error.contains("groups.g"), qPrintable(error));
        QByteArrayList groups;
        groups.reserve(MaxPolicyEntries + 1);
        for (qsizetype i = 0; i <= MaxPolicyEntries; ++i)
            groups.append("\"g" + QByteArray::number(i) + "\": []");
        QVERIFY(!parseHubPolicy(R"({"groups": {)" + groups.join(',') + R"(}, "allot": []})", &error));
        QVERIFY2(error.contains("groups"), qPrintable(error));
    }

    void takesTheAgentFromItsCertificate() {
        const QString suffix = "agents.example";
        QCOMPARE(CertificateAuthorizer::agentIn({"other.example", "shop-lead.agents.example"}, suffix),
                 QString("shop-lead"));
        QCOMPARE(CertificateAuthorizer::agentIn({"shop.agents.example"}, "." + suffix), QString("shop"));
        const QStringList strangers{"agents.example",      "a.b.agents.example", "*.agents.example",
                                    "shop-agents.example", ".agents.example",    "shop.agents.example.evil"};
        for (const QString &name : strangers)
            QVERIFY2(CertificateAuthorizer::agentIn({name}, suffix).isEmpty(), qPrintable(name));
    }

    // A certificate renewed before its key doesn't fit the key the hub has:
    // the hub keeps serving the pair it had until both are new, and won't
    // start with a pair that doesn't fit.
    void theHubTakesOnlyACertificateThatFitsItsKey() {
        const QTemporaryDir dir;
        const auto make = [&dir](const QString &name) {
            QProcess openssl;
            openssl.start("openssl", {"req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes",
                                      "-days", "2", "-subj", "/CN=" + name, "-keyout", dir.filePath(name + ".key"),
                                      "-out", dir.filePath(name + ".crt")});
            return openssl.waitForFinished(30000) && openssl.exitStatus() == QProcess::NormalExit
                   && openssl.exitCode() == 0;
        };
        QVERIFY(make("one") && make("two"));
        const auto install = [&dir](const QString &name, const char *kind) {
            const QString live = dir.filePath(QString("live.") + kind);
            return (!QFile::exists(live) || QFile::remove(live)) && QFile::copy(dir.filePath(name + "." + kind), live);
        };
        QVERIFY(install("one", "crt") && install("one", "key"));

        const Nobody nobody;
        FakeHubStore store;
        const FakeClock clock(1'000);
        HubService service(store, clock);
        const FakeUsageStore usage;
        FakeFitCache cache;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const FakeBudgetStore budgets;
        const FleetReports reports({}, {store, usage, cache, budgets}, names, clock);
        HubListen where;
        where.port = 0;
        where.certFile = dir.filePath("live.crt");
        where.keyFile = dir.filePath("live.key");
        HubServer server(service, reports, nobody);
        QString error;
        QVERIFY2(server.listen(where, &error), qPrintable(error));
        const auto served = [&server] {
            QSslSocket socket;
            socket.setPeerVerifyMode(QSslSocket::VerifyNone);
            socket.connectToHostEncrypted("127.0.0.1", server.port());
            if (!QTest::qWaitFor([&socket] { return socket.isEncrypted(); }, QDeadlineTimer(10000)))
                return QString("no handshake: %1").arg(socket.errorString());
            return socket.peerCertificate().subjectInfo(QSslCertificate::CommonName).value(0);
        };
        QCOMPARE(served(), QString("one"));

        QVERIFY(install("two", "crt"));
        QVERIFY(!server.reloadCertificates());
        QCOMPARE(served(), QString("one"));
        QVERIFY(install("two", "key"));
        QVERIFY(server.reloadCertificates());
        QCOMPARE(served(), QString("two"));

        where.keyFile = dir.filePath("one.key");
        HubServer mismatched(service, reports, nobody);
        QVERIFY(!mismatched.listen(where, &error));
        QVERIFY2(error.contains("isn't the certificate"), qPrintable(error));
    }

    // A connection has one proof of who is asking: a key, as saved before there
    // were certificates, or a certificate's files. Cached answers of one are
    // never taken for the other's, and a key connection's stay its own.
    void aHubConnectionHasAKeyOrACertificate() {
        const QTemporaryDir dir;
        qputenv("ALLOT_CONFIG_DIR", dir.path().toUtf8());
        const auto unset = qScopeGuard([] { qunsetenv("ALLOT_CONFIG_DIR"); });
        QString error;
        // What a saved file loads as; one without an address when it is refused.
        const auto saved = [&dir, &error](const QJsonObject &json) {
            write(dir.filePath("hub"), QJsonDocument(json).toJson());
            QFile::setPermissions(dir.filePath("hub"), QFile::ReadOwner | QFile::WriteOwner);
            error.clear();
            return loadHubConnection(&error).value_or(HubConnection{});
        };
        const QString url = "https://hub.example";
        const HubConnection key = saved({{"url", url}, {"key", "alk_x"}});
        QVERIFY2(key.url == url && key.key == "alk_x" && !key.usesCertificate(), qPrintable(error));
        const QByteArray named = QCryptographicHash::hash((url + "\nalk_x").toUtf8(), QCryptographicHash::Sha256);
        QCOMPARE(hubConnectionId(key), QString::fromLatin1(named.toHex().first(16)));

        const HubConnection cert = saved({{"url", url}, {"certFile", "/a.crt"}, {"keyFile", "/a.key"}});
        QVERIFY2(cert.url == url && cert.usesCertificate(), qPrintable(error));
        QVERIFY(hubConnectionId(cert) != hubConnectionId(key));
        QVERIFY(saveHubConnection(cert, &error));
        const HubConnection again = loadHubConnection(&error).value_or(HubConnection{});
        QVERIFY(again.certFile == "/a.crt" && again.keyFile == "/a.key" && again.key.isEmpty());

        const QList<QJsonObject> wrong{
            {{"url", url}, {"certFile", "/a.crt"}},
            {{"url", url}, {"keyFile", "/a.key"}},
            {{"url", url}, {"key", "alk_x"}, {"certFile", "/a.crt"}, {"keyFile", "/a.key"}},
            {{"url", "http://127.0.0.1:1"}, {"certFile", "/a.crt"}, {"keyFile", "/a.key"}},
            {{"certFile", "/a.crt"}, {"keyFile", "/a.key"}},
        };
        for (const QJsonObject &json : wrong) {
            const QByteArray text = QJsonDocument(json).toJson();
            QVERIFY2(saved(json).url.isEmpty(), text.constData());
            QVERIFY2(!error.isEmpty(), text.constData());
        }
    }

    // The listener for client certificates reads its certificate, its key and
    // the authorities it lets in again, without a restart (its timer does it
    // every minute): a renewed server certificate is served, and a client CA
    // replaced lets in the new authority's agents and no longer the old one's.
    void theMtlsListenerRereadsItsFiles() {
        const QTemporaryDir dir;
        QVERIFY(makeCertificate(dir, "ca-one") && makeCertificate(dir, "ca-two"));
        QVERIFY(makeCertificate(dir, "server-one") && makeCertificate(dir, "server-two"));
        QVERIFY(makeCertificate(dir, "agent-one", "ca-one", "DNS:one.agents.example"));
        QVERIFY(makeCertificate(dir, "agent-two", "ca-two", "DNS:two.agents.example"));
        QVERIFY(installFile(dir, "server-one.crt", "live.crt") && installFile(dir, "server-one.key", "live.key"));
        QVERIFY(installFile(dir, "ca-one.crt", "live-ca.crt"));
        HubListen where;
        where.port = 0;
        where.certFile = dir.filePath("live.crt");
        where.keyFile = dir.filePath("live.key");
        where.clientCaFile = dir.filePath("live-ca.crt");
        FakeHub hub;
        const Nobody nobody;
        HubServer server(hub.service, hub.reports, nobody);
        QString error;
        QVERIFY2(server.listen(where, &error), qPrintable(error));
        // The server's name and the health status line, for an agent's
        // certificate; no status when it isn't let in.
        const auto health = [&dir, &server](const QString &agent) {
            QSslSocket socket;
            socket.setPeerVerifyMode(QSslSocket::VerifyNone);
            socket.setLocalCertificate(dir.filePath(agent + ".crt"));
            socket.setPrivateKey(dir.filePath(agent + ".key"), QSsl::Ec);
            socket.connectToHostEncrypted("127.0.0.1", server.port());
            const QByteArray status = statusLineOf(socket, "GET /v1/health HTTP/1.1\r\nHost: localhost\r\n\r\n");
            return socket.peerCertificate().subjectInfo(QSslCertificate::CommonName).value(0) + " "
                   + QString::fromLatin1(status);
        };
        QCOMPARE(health("agent-one"), QString("server-one HTTP/1.1 200 OK"));
        QVERIFY(!health("agent-two").contains("200"));

        QVERIFY(installFile(dir, "ca-two.crt", "live-ca.crt"));
        QVERIFY(installFile(dir, "server-two.crt", "live.crt") && installFile(dir, "server-two.key", "live.key"));
        QVERIFY(server.reloadCertificates());
        QCOMPARE(health("agent-two"), QString("server-two HTTP/1.1 200 OK"));
        QVERIFY(!health("agent-one").contains("200"));
    }

    // Health is the database's: 200 while it answers and 503 once it doesn't,
    // with no key, over plain HTTP when the listener has no certificate (a
    // proxy in front terminates TLS).
    void theHubsHealthIsItsDatabases() {
        FakeHub hub;
        const Nobody nobody;
        HubMetrics metrics;
        HubServer server(hub.service, hub.reports, nobody, &metrics);
        server.serveMetrics();
        HubListen where;
        where.port = 0;
        QString error;
        QVERIFY2(server.listen(where, &error), qPrintable(error));
        QCOMPARE(plainGet(server.port(), "/v1/health"), QByteArray("HTTP/1.1 200 OK"));
        QCOMPARE(plainGet(server.port(), "/v1/pools"), QByteArray("HTTP/1.1 401 Unauthorized"));
        QCOMPARE(plainGet(server.port(), "/metrics"), QByteArray("HTTP/1.1 200 OK"));
        hub.store.unusable = true;
        QCOMPARE(plainGet(server.port(), "/v1/health"), QByteArray("HTTP/1.1 503 Service Unavailable"));
        QCOMPARE(plainGet(server.port(), "/nothing/here"), QByteArray("HTTP/1.1 404 Not Found"));

        // Each was counted, under its route.
        const QByteArrayList lines = metrics.text(hub.service.pools(), hub.service.healthy(), false).split('\n');
        for (const char *line :
             {R"(allot_hub_requests_total{route="/v1/health",status="200"} 1)",
              R"(allot_hub_requests_total{route="/v1/health",status="503"} 1)",
              R"(allot_hub_requests_total{route="/v1/pools",status="401"} 1)",
              R"(allot_hub_requests_total{route="/metrics",status="200"} 1)",
              R"(allot_hub_requests_total{route="other",status="404"} 1)", "allot_hub_database_up 0"})
            QVERIFY2(lines.contains(line), line);

        // Without serveMetrics() there are none to read.
        HubServer quiet(hub.service, hub.reports, nobody, &metrics);
        QVERIFY2(quiet.listen(where, &error), qPrintable(error));
        QCOMPARE(plainGet(quiet.port(), "/metrics"), QByteArray("HTTP/1.1 404 Not Found"));
    }

    // The metrics are Prometheus' text format: each with its HELP and TYPE,
    // labels escaped, and made-up paths counted under one route. Each pool's
    // own series are only for a caller who may read the pools.
    void theHubsMetricsAreInPrometheusText() {
        HubMetrics metrics;
        metrics.answered("/v1/pools", 200);
        metrics.answered("/v1/pools", 200);
        metrics.answered("/v1/pools", 401);
        metrics.answered("/wp-admin", 404);
        metrics.answered("/.env", 404);
        metrics.ingested({3, 1, 4, 2, 6});
        metrics.ingested({1, 0, 1, 0});
        HubService::PoolsAnswer pools;
        pools.at = 100'000;
        Pool pool;
        // An account named a"b\, whose quote and backslash are escaped in a label.
        const std::string odd = std::string("a") + '"' + "b" + '\\';
        const QByteArray escaped = QByteArray("a") + '\\' + '"' + "b" + '\\' + '\\';
        pool.id = "p-" + odd;
        pool.provider = "p";
        pool.account = odd;
        pool.tightest = "week";
        pool.headroom = 12.5;
        pool.updatedAt = 40'000;
        pool.fresh = true;
        pools.pools = {pool};
        // Without leave to read the pools, only how many there are.
        const QByteArray bare = metrics.text(pools, true, false);
        QVERIFY(bare.split('\n').contains("allot_hub_pools 1"));
        QVERIFY2(!bare.contains("allot_hub_pool_") && !bare.contains("p-a"), bare.constData());
        const QByteArray text = metrics.text(pools, true, true);
        const QByteArrayList lines = text.split('\n');
        for (const char *line : {R"(allot_hub_requests_total{route="/v1/pools",status="200"} 2)",
                                 R"(allot_hub_requests_total{route="/v1/pools",status="401"} 1)",
                                 R"(allot_hub_requests_total{route="other",status="404"} 2)",
                                 "allot_hub_ingested_messages_total 4", "allot_hub_ingested_readings_total 1",
                                 "allot_hub_ingested_limits_total 6", "allot_hub_duplicate_items_total 5",
                                 "allot_hub_refused_items_total 2", "allot_hub_database_up 1", "allot_hub_pools 1"})
            QVERIFY2(lines.contains(line), line);
        const QByteArray id = "{pool=\"p-" + escaped + '"';
        // No window label: a series stays one series when its tightest window changes.
        for (const QByteArray &line :
             {"allot_hub_pool_headroom_percent" + id + R"(,provider="p",account=")" + escaped + R"("} 12.5)",
              "allot_hub_pool_age_seconds" + id + "} 60", "allot_hub_pool_fresh" + id + "} 1"})
            QVERIFY2(lines.contains(line), line.constData());
        QVERIFY(text.endsWith('\n'));
        // Every sample is a metric that was declared, as NAME{LABELS} VALUE.
        static const QRegularExpression sample("^([a-z_]+)(\\{.*\\})? [0-9.e+-]+$");
        for (const QByteArray &line : lines) {
            if (line.isEmpty() || line.startsWith('#'))
                continue;
            const QRegularExpressionMatch match = sample.match(QString::fromUtf8(line));
            QVERIFY2(match.hasMatch(), line.constData());
            QVERIFY2(text.contains("# TYPE " + match.captured(1).toUtf8() + " "), line.constData());
            QVERIFY2(text.contains("# HELP " + match.captured(1).toUtf8() + " "), line.constData());
        }
    }

    // A backup is the database as it was at one moment, made while another
    // connection is in the middle of writing, and the database stays in WAL
    // mode. A failed one leaves nothing behind; a new one replaces the old.
    void theHubBacksUpWhileItRuns() {
        const QTemporaryDir dir;
        SqliteStore db(dir.filePath("hub.db"));
        SqliteHub hub(db);
        QVERIFY(hub.usable());
        IngestBatch batch;
        batch.machine = "vm-1";
        batch.messages = {{"p", Message{"msg_1", 10, "allot", std::string("s1"), {}, {}, {}}, "main"}};
        batch.readings = {poolReading("main", "week", 40, 10)};
        QVERIFY(hub.ingest(batch, 100));
        QVERIFY(hub.addKey("laptop", hubKeyHash(newHubKey()), 1));
        const QString copy = dir.filePath("copy.db");
        {
            QSqlDatabase writer = QSqlDatabase::addDatabase("QSQLITE", "hub-writer");
            writer.setDatabaseName(dir.filePath("hub.db"));
            QVERIFY(writer.open());
            QSqlQuery w(writer);
            QVERIFY(w.exec("BEGIN IMMEDIATE"));
            QVERIFY(w.exec("INSERT INTO hub_keys(name, hash, created) VALUES('half', 'h', 1)"));
            const Outcome first = hub.backup(copy);
            QVERIFY2(first.ok(), first.error.c_str());
            QVERIFY(w.exec("COMMIT"));
        }
        QSqlDatabase::removeDatabase("hub-writer");
        QVERIFY(!QFile::exists(copy + ".partial"));
        const QFileDevice::Permissions world = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup
                                               | QFileDevice::ReadOther | QFileDevice::WriteOther
                                               | QFileDevice::ExeOther;
        QCOMPARE(QFile::permissions(copy) & world, QFileDevice::Permissions());
        QVERIFY((QFile::permissions(copy) & (QFileDevice::ReadOwner | QFileDevice::WriteOwner))
                == (QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        const auto keysIn = [](const QString &file) {
            SqliteStore store(file);
            const std::vector<SqliteHub::Key> keys = SqliteHub(store).keys();
            QStringList names;
            names.reserve(static_cast<qsizetype>(keys.size()));
            for (const SqliteHub::Key &key : keys)
                names.append(key.name);
            return names;
        };
        QCOMPARE(keysIn(copy), QStringList{"laptop"});
        {
            SqliteStore copied(copy);
            const SqliteHub copiedHub(copied);
            QCOMPARE(copied.messages("p", 0).size(), std::size_t{1});
            QCOMPARE(copiedHub.latestReadings().size(), std::size_t{1});
            QSqlQuery check(copied.db());
            QVERIFY(check.exec("PRAGMA integrity_check") && check.next());
            QCOMPARE(check.value(0).toString(), QString("ok"));
        }
        {
            QSqlQuery mode(db.db());
            QVERIFY(mode.exec("PRAGMA journal_mode") && mode.next());
            QCOMPARE(mode.value(0).toString(), QString("wal"));
        }

        const Outcome second = hub.backup(copy);
        QVERIFY2(second.ok(), second.error.c_str());
        QCOMPARE(QFile::permissions(copy) & world, QFileDevice::Permissions());
        QCOMPARE(keysIn(copy), (QStringList{"half", "laptop"}));
        const QString nowhere = dir.filePath("missing/copy.db");
        const Outcome missing = hub.backup(nowhere);
        QVERIFY(!missing.ok());
        QVERIFY(!missing.error.empty());
        QVERIFY(!QFile::exists(nowhere) && !QFile::exists(nowhere + ".partial"));
        // The copy was made in a directory of its own, gone once it is done.
        QCOMPARE(
            QDir(dir.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).filter("allot-backup"),
            QStringList());
    }

    // A backup never writes over the database it copies, or the files SQLite
    // keeps beside it, by whatever path it is named.
    void theHubWontBackUpOverItsOwnDatabase() {
        const QTemporaryDir dir;
        SqliteStore db(dir.filePath("hub.db"));
        SqliteHub hub(db);
        QVERIFY(hub.addKey("laptop", hubKeyHash(newHubKey()), 1));
        QVERIFY(QFile::link(dir.filePath("hub.db"), dir.filePath("link.db")));
        QVERIFY(QDir(dir.path()).mkdir("sub"));
        const QStringList forbidden{dir.filePath("hub.db"),     dir.filePath("hub.db-wal"),
                                    dir.filePath("hub.db-shm"), dir.filePath("hub.db-journal"),
                                    dir.filePath("link.db"),    dir.filePath("sub/../hub.db")};
        for (const QString &file : forbidden) {
            const Outcome r = hub.backup(file);
            QVERIFY2(!r.ok(), qPrintable(file));
            QVERIFY2(r.error.find("is the hub's database") != std::string::npos, r.error.c_str());
        }
        // Opened through a symlink, SQLite still keeps its sidecars beside the
        // target, so those must be refused too.
        {
            SqliteStore viaLink(dir.filePath("link.db"));
            const SqliteHub linkedHub(viaLink);
            for (const QString &file : forbidden) {
                const Outcome r = linkedHub.backup(file);
                QVERIFY2(!r.ok(), qPrintable(file));
                QVERIFY2(r.error.find("is the hub's database") != std::string::npos, r.error.c_str());
            }
        }
        QVERIFY(!QFile::exists(dir.filePath("hub.db-journal")));
        QVERIFY(hub.usable());
        QCOMPARE(hub.keys().size(), std::size_t{1});
    }

    // A database whose tables are gone doesn't answer, and says so.
    void aHubStoreWithoutItsTablesIsntUsable() {
        for (const char *table : {"hub_keys", "machines"}) {
            const QTemporaryDir dir;
            SqliteStore db(dir.filePath("hub.db"));
            const SqliteHub hub(db);
            QVERIFY(hub.usable());
            {
                QSqlDatabase other = QSqlDatabase::addDatabase("QSQLITE", "hub-breaker");
                other.setDatabaseName(dir.filePath("hub.db"));
                QVERIFY(other.open());
                QVERIFY(QSqlQuery(other).exec(QStringLiteral("DROP TABLE %1").arg(table)));
            }
            QSqlDatabase::removeDatabase("hub-breaker");
            QVERIFY2(!hub.usable(), table);
        }
    }

    // A database whose file was deleted, or replaced by another, still answers
    // reads from the file the hub has open; it isn't usable all the same.
    void aHubStoreWhoseFileIsGoneIsntUsable() {
        const QTemporaryDir dir;
        {
            SqliteStore db(dir.filePath("hub.db"));
            const SqliteHub hub(db);
            QVERIFY(hub.usable());
            QVERIFY(QFile::remove(dir.filePath("hub.db")));
            QVERIFY(!hub.usable());
        }
        SqliteStore db(dir.filePath("other.db"));
        const SqliteHub hub(db);
        QVERIFY(hub.usable());
        {
            const SqliteStore elsewhere(dir.filePath("new.db"));
        }
        QVERIFY(QFile::remove(dir.filePath("other.db")));
        QVERIFY(QFile::rename(dir.filePath("new.db"), dir.filePath("other.db")));
        QVERIFY(!hub.usable());
    }

    // A push with the plan's readings is let in by one version of the policy
    // for both its usage and its readings: one imported while it is looked at
    // can't make up a permission no version gives.
    void aPushIsDecidedOnOnePolicy() {
        // Reads the next of its policies each time it is asked, as the
        // certificate authorizer reads whatever was imported last.
        struct Changing : HubAuthorizer {
            std::vector<HubPolicy> policies;
            mutable std::size_t reads = 0;
            [[nodiscard]] HubCaller access(const QHttpServerRequest & /*request*/,
                                           const std::vector<HubAction> &actions) const override {
                const HubPolicy &policy = policies[std::min(reads++, policies.size() - 1)];
                HubCaller caller{HubCaller::Verdict::Allowed, "agent-1", "agent-1", {}, {}};
                for (const HubAction action : actions)
                    if (!policy.allows("agent-1", action))
                        caller.refused.push_back(action);
                if (!caller.refused.empty())
                    caller.verdict = HubCaller::Verdict::Forbidden;
                return caller;
            }
            [[nodiscard]] QString needed() const override { return {}; }
        };
        const HubPolicy usage{{}, {{{"agent-1"}, {HubAction::Push}}}};
        const HubPolicy readings{{}, {{{"agent-1"}, {HubAction::PushReadings}}}};
        const HubPolicy both{{}, {{{"agent-1"}, {HubAction::Push, HubAction::PushReadings}}}};
        const QByteArray body = R"({"machine": "agent-1", "messages": [], "readings": [{"provider": "p", "ts": 1,)"
                                R"( "source": "line", "window": "week", "percent": 9, "account": "main"}]})";
        const auto post = [&body](quint16 port) {
            QTcpSocket socket;
            socket.connectToHost(QHostAddress::LocalHost, port);
            socket.write("POST /v1/ingest HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/json\r\n"
                         "Content-Length: "
                         + QByteArray::number(body.size()) + "\r\n\r\n" + body);
            QByteArray answer;
            static_cast<void>(QTest::qWaitFor(
                [&socket, &answer] {
                    answer += socket.readAll();
                    return answer.contains("\r\n");
                },
                QDeadlineTimer(10000)));
            return answer.left(answer.indexOf("\r\n"));
        };
        FakeHubStore store;
        const FakeClock clock(1'000);
        HubService service(store, clock);
        const FakeUsageStore fleetUsage;
        FakeFitCache cache;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const FakeBudgetStore budgets;
        const FleetReports reports({}, {store, fleetUsage, cache, budgets}, names, clock);
        HubListen where;
        where.port = 0;
        for (const auto &[seen, answer] : std::vector<std::pair<std::vector<HubPolicy>, QByteArray>>{
                 {{usage, readings}, "403"}, {{usage, usage}, "403"}, {{both, both}, "200"}}) {
            Changing changing;
            changing.policies = seen;
            HubServer server(service, reports, changing);
            QString error;
            QVERIFY2(server.listen(where, &error), qPrintable(error));
            const QByteArray status = post(server.port());
            QVERIFY2(status.contains(" " + answer + " "), status.constData());
        }
        QCOMPARE(store.batches.size(), std::size_t{1});
    }

    // What pushes write, the hub reads back as it was.
    void theHubReadsWhatPushesWrite() {
        IngestBatch batch;
        batch.machine = "agent \"1\"\n\\ é";
        Message full{"msg_1", 1790000000123, "shop", std::string("s1"), std::string("m"), std::string("f"), {}};
        full.tokens.input = 1;
        full.tokens.output = std::int64_t{1099511627776};
        full.tokens.cacheWrite5m = 3;
        full.tokens.cacheWrite1h = 4;
        full.tokens.cacheRead = 5;
        batch.messages = {{"p", full, "work"}, {"p", Message{"msg_2", 1, "shop", {}, {}, {}, {}}, ""}};
        Reading reading = poolReading("work", "week", 42.1, 105);
        reading.provider = "p";
        batch.readings = {reading};
        QJsonParseError error{};
        const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(Plain::pushText(batch)), &error);
        QCOMPARE(error.error, QJsonParseError::NoError);
        IngestBatch read;
        QString problem;
        QVERIFY(readBatch(doc.object(), &read, &problem));
        QCOMPARE(read.machine, batch.machine);
        QCOMPARE(read.messages.size(), std::size_t{2});
        const Message &back = read.messages[0].message;
        QCOMPARE(back.id, full.id);
        QCOMPARE(back.ts, full.ts);
        QCOMPARE(back.session, full.session);
        QCOMPARE(back.model, full.model);
        QCOMPARE(back.family, full.family);
        QCOMPARE(back.tokens.output, full.tokens.output);
        QCOMPARE(back.tokens.total(), full.tokens.total());
        QCOMPARE(read.messages[0].account, std::string("work"));
        QVERIFY(!read.messages[1].message.session.has_value());
        QCOMPARE(read.readings.at(0).percent, 42.1);
        QCOMPARE(read.readings.at(0).window, reading.window);
        QCOMPARE(read.readings.at(0).resetsAt, reading.resetsAt);

        // A byte that isn't UTF-8 would have the hub refuse the push for ever.
        batch.machine = "a\xFF"
                        "b\xC3"
                        "c\xED\xA0\x80 \xF0\x9F\x98\x80";
        const QJsonDocument mended = QJsonDocument::fromJson(QByteArray::fromStdString(Plain::pushText(batch)), &error);
        QCOMPARE(error.error, QJsonParseError::NoError);
        QCOMPARE(mended.object().value("machine").toString(),
                 QString::fromUtf8("a\uFFFDb\uFFFDc\uFFFD\uFFFD\uFFFD \U0001F600"));
        // No machine: none is sent, and the hub reads it as none.
        batch.machine.clear();
        const QJsonDocument unnamed =
            QJsonDocument::fromJson(QByteArray::fromStdString(Plain::pushText(batch)), &error);
        QCOMPARE(error.error, QJsonParseError::NoError);
        QVERIFY(!unnamed.object().contains("machine"));
        QVERIFY(readBatch(unnamed.object(), &read, &problem));
        QVERIFY(read.machine.empty());
        QCOMPARE(read.messages.size(), std::size_t{2});

        QVERIFY(Plain::pushOutcome(200, R"({"ok":true,"messages":2})").ok());
        // A hub from before the limits drops them without a word: they aren't sent.
        QVERIFY(!Plain::pushOutcome(200, R"({"ok":true,"messages":0})", true).ok());
        QVERIFY(Plain::pushOutcome(200, R"({"ok":true,"messages":0,"limits":0})", true).ok());
        QVERIFY(!Plain::pushOutcome(200, "<html>").ok());
        QVERIFY(!Plain::pushOutcome(200, R"({"ok":false})").ok());
        QCOMPARE(Plain::pushOutcome(401, R"({"ok":false,"error":"no key"})").error,
                 std::string("The hub refused the push (HTTP 401): no key"));
    }

    // ProtoJSON of workfort.allot.v1.UsageAttribution, on the record it is of:
    // what isn't known is left out, down to the whole of it. The hub takes both.
    void pushesSayWhichRunARecordIsOf() {
        PushedMessage full{"p", Message{"msg_1", 1, "shop", {}, {}, {}, {}}, "work"};
        full.attribution = {"agt \"1\"", "adjutant-native", "tm_1", "prj_1", "ins_1", "wi_1", "run_1", "turn_1"};
        PushedMessage part = full;
        part.attribution = {};
        part.attribution.runtime = "adjutant-acp";
        PushedMessage none = full;
        none.attribution = {};
        LimitEvent limit;
        limit.provider = "p";
        limit.account = "work";
        limit.attribution = full.attribution;
        IngestBatch batch;
        batch.messages = {full, part, none};
        batch.limits = {limit, LimitEvent{}};
        const QJsonObject json = QJsonDocument::fromJson(QByteArray::fromStdString(Plain::pushText(batch))).object();
        const QJsonObject expected{{"agentId", "agt \"1\""},     {"runtime", "adjutant-native"},
                                   {"flowTeamId", "tm_1"},       {"flowProjectId", "prj_1"},
                                   {"flowInstanceId", "ins_1"},  {"flowWorkItemId", "wi_1"},
                                   {"flowWorkerRunId", "run_1"}, {"turnId", "turn_1"}};
        const QJsonArray messages = json.value("messages").toArray();
        QCOMPARE(messages.at(0).toObject().value("attribution").toObject(), expected);
        QCOMPARE(messages.at(1).toObject().value("attribution").toObject(), (QJsonObject{{"runtime", "adjutant-acp"}}));
        QVERIFY(!messages.at(2).toObject().contains("attribution"));
        const QJsonArray limits = json.value("limits").toArray();
        QCOMPARE(limits.at(0).toObject().value("attribution").toObject(), expected);
        QVERIFY(!limits.at(1).toObject().contains("attribution"));
        QVERIFY(!json.contains("attribution"));
        IngestBatch read;
        QString problem;
        QVERIFY(readBatch(json, &read, &problem));
        QCOMPARE(read.messages.size(), std::size_t{3});
        QCOMPARE(read.messages[0].message.id, std::string("msg_1"));
        QCOMPARE(read.limits.size(), std::size_t{2});
    }

    // Proto's helpers write int64 as strings and its own field names; both forms are read, mixed or not.
    void theHubReadsProtoJsonPushes_data() {
        QTest::addColumn<QByteArray>("integers");
        QTest::addColumn<QByteArray>("resetsAt");
        QTest::addColumn<QByteArray>("retryAt");
        QTest::newRow("numbers, camelCase") << QByteArray("%1") << QByteArray("resetsAt") << QByteArray("retryAt");
        QTest::newRow("numbers, proto names") << QByteArray("%1") << QByteArray("resets_at") << QByteArray("retry_at");
        QTest::newRow("strings, camelCase") << QByteArray("\"%1\"") << QByteArray("resetsAt") << QByteArray("retryAt");
        QTest::newRow("strings, proto names")
            << QByteArray("\"%1\"") << QByteArray("resets_at") << QByteArray("retry_at");
    }
    void theHubReadsProtoJsonPushes() {
        QFETCH(const QByteArray, integers);
        QFETCH(const QByteArray, resetsAt);
        QFETCH(const QByteArray, retryAt);
        const auto n = [&integers](std::int64_t value) {
            return QByteArray(integers).replace("%1", QByteArray::number(static_cast<qint64>(value)));
        };
        const std::int64_t ts = 1790000000123;
        // More than a double holds exactly.
        const std::int64_t large = 9007199254740993;
        const QByteArray push =
            R"({"machine": "vm", "messages": [{"provider": "p", "id": "m", "project": "shop", "ts": )" + n(ts)
            + R"(, "input": )" + n(large) + R"(, "output": )" + n(2) + R"(, "cw5m": )" + n(3) + R"(, "cw1h": )" + n(4)
            + R"(, "cr": )" + n(5)
            + R"(}], "readings": [{"provider": "p", "source": "line", "window": "w", "percent": 1, "ts": )" + n(ts)
            + ", \"" + resetsAt + "\": " + n(ts + 1) + R"(}], "limits": [{"provider": "p", "account": "a", "ts": )"
            + n(ts) + ", \"" + retryAt + "\": " + n(ts + 2) + ", \"" + resetsAt + "\": " + n(ts + 3) + "}]}";
        QJsonParseError parsed{};
        const QJsonDocument doc = QJsonDocument::fromJson(push, &parsed);
        QCOMPARE(parsed.error, QJsonParseError::NoError);
        IngestBatch read;
        QString problem;
        QVERIFY(readBatch(doc.object(), &read, &problem));
        const Message &message = read.messages.at(0).message;
        QCOMPARE(message.ts, ts);
        QCOMPARE(message.tokens.input, large);
        QCOMPARE(message.tokens.output, std::int64_t{2});
        QCOMPARE(message.tokens.cacheWrite5m, std::int64_t{3});
        QCOMPARE(message.tokens.cacheWrite1h, std::int64_t{4});
        QCOMPARE(message.tokens.cacheRead, std::int64_t{5});
        QCOMPARE(read.readings.at(0).ts, ts);
        QCOMPARE(read.readings.at(0).resetsAt, ts + 1);
        QCOMPARE(read.limits.at(0).ts, ts);
        QCOMPARE(read.limits.at(0).retryAt, ts + 2);
        QCOMPARE(read.limits.at(0).resetsAt, ts + 3);
    }

    // A string that is no integer is as good as none: the time is refused, the count zero.
    void theHubRefusesTextForIntegers() {
        const QJsonObject json{
            {"messages", QJsonArray{QJsonObject{{"ts", "soon"}, {"input", "1.5"}, {"output", ""}, {"cr", "-5"}}}},
            {"readings", QJsonArray{QJsonObject{{"ts", "99999999999999999999"}, {"resets_at", "later"}},
                                    QJsonObject{{"resetsAt", QJsonValue::Null}, {"resets_at", "7"}},
                                    QJsonObject{{"resetsAt", 8}, {"resets_at", "7"}}}}};
        IngestBatch read;
        QString problem;
        QVERIFY(readBatch(json, &read, &problem));
        QCOMPARE(read.messages.at(0).message.ts, std::int64_t{-1});
        QCOMPARE(read.messages.at(0).message.tokens.total(), std::int64_t{0});
        QCOMPARE(read.readings.at(0).ts, std::int64_t{-1});
        QCOMPARE(read.readings.at(0).resetsAt, std::int64_t{0});
        QCOMPARE(read.readings.at(1).resetsAt, std::int64_t{7});
        QCOMPARE(read.readings.at(2).resetsAt, std::int64_t{8});
    }

    void pushStateSurvivesAndIsHeldByOne() {
        const QTemporaryDir dir;
        const std::string folder = toStd(dir.filePath("state/allot"));
        QVERIFY(Plain::makePrivateFolder(folder));
        QCOMPARE(QFileInfo(toQt(folder)).permissions() & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
        // One that others could read is closed to them.
        QVERIFY(QFile::setPermissions(toQt(folder), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner
                                                        | QFile::ReadOther | QFile::ExeOther));
        QVERIFY(Plain::makePrivateFolder(folder));
        QCOMPARE(QFileInfo(toQt(folder)).permissions() & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
        Plain::CursorFiles files(folder);
        QVERIFY(files.cursor("p").positions.empty());
        UsageCursor cursor;
        cursor.positions = {{"/a \"b\"/é.jsonl", 12},
                            {"/a/b#tail", std::int64_t{9223372036854775807}},
                            {"/c#tail", std::int64_t{4611686018427387905}}};
        cursor.projects = {{"-work-app", "/work/app"}};
        QVERIFY(files.setCursor("p", cursor));
        QCOMPARE(files.cursor("p").positions.at("/a \"b\"/é.jsonl"), std::int64_t{12});
        // Checksums: a double would round them.
        QCOMPARE(files.cursor("p").positions, cursor.positions);
        QCOMPARE(files.cursor("p").projects, cursor.projects);
        QVERIFY(files.cursor("other").positions.empty());
        QVERIFY(!Plain::CursorFiles(toStd(dir.filePath("none"))).setCursor("p", cursor));

        const std::string lock = folder + "/push.lock";
        {
            const Plain::FileLock first(lock, std::chrono::milliseconds{0});
            QVERIFY(first.held());
            QVERIFY(!Plain::FileLock(lock, std::chrono::milliseconds{60}).held());
        }
        QVERIFY(Plain::FileLock(lock, std::chrono::milliseconds{0}).held());
    }

    void allotPushIsSetUpByItsEnvironment() {
        const QTemporaryDir dir;
        std::map<std::string, std::string> set;
        const Environment env = [&set](const std::string &name) {
            const auto found = set.find(name);
            return found == set.end() ? std::string() : found->second;
        };
        QVERIFY(pushConfig(env).error.find("ALLOT_HUB_URL") != std::string::npos);
        set["ALLOT_HUB_URL"] = "http://allot.example/";
        QVERIFY(pushConfig(env).error.find("https://") != std::string::npos);
        // Plain http only to this machine, whatever an address is made to look like.
        for (const char *url :
             {"http://127.0.0.1:x@203.0.113.1:9", "http://127.0.0.1:80@203.0.113.1",
              "http://127.0.0.1:", "http://127.0.0.1:0", "http://127.0.0.1:70000", "http://127.0.0.1:80?@h"}) {
            set["ALLOT_HUB_URL"] = url;
            QVERIFY2(pushConfig(env).error.find("https://") != std::string::npos, url);
        }
        set["ALLOT_HUB_URL"] = "http://127.0.0.1:17300/";
        QVERIFY(pushConfig(env).error.find("ALLOT_CLIENT_CERT") != std::string::npos);
        set["ALLOT_HUB_URL"] = "https://allot.example/";
        QVERIFY(pushConfig(env).error.find("ALLOT_CLIENT_CERT") != std::string::npos);
        set["ADJUTANT_TLS_CERT"] = "/tls/cert";
        set["ADJUTANT_TLS_KEY"] = "/tls/key";
        set["ADJUTANT_TLS_CA"] = "/tls/ca";
        set["ADJUTANT_WORKSPACE"] = toStd(dir.filePath("workspace"));
        QVERIFY(pushConfig(env).error.find("ALLOT_STATE_DIR") != std::string::npos);
        set["ADJUTANT_STATE_DIR"] = "/state";
        // With a certificate the hub names the machine: Adjutant's name for the
        // agent, which may be a display name, isn't sent for it.
        set["ADJUTANT_AGENT_NAME"] = "Display Name";
        PushConfig config = pushConfig(env);
        QCOMPARE(config.error, std::string());
        QCOMPARE(config.hub.url, std::string("https://allot.example"));
        QCOMPARE(config.hub.certFile, std::string("/tls/cert"));
        QCOMPARE(config.hub.caFile, std::string("/tls/ca"));
        QVERIFY(config.machine.empty());
        QCOMPARE(config.stateFolder, std::string("/state/allot"));
        set["ALLOT_MACHINE"] = "agent-1";
        config = pushConfig(env);
        QCOMPARE(config.error, std::string());
        QCOMPARE(config.machine, std::string("agent-1"));
        QCOMPARE(config.stateFolder, std::string("/state/allot"));
        QVERIFY(config.account.empty());
        // The account: Adjutant's, unless allot's own is set.
        set["ADJUTANT_ACCOUNT"] = "adjutant";
        QCOMPARE(pushConfig(env).account, std::string("adjutant"));
        set["ALLOT_ACCOUNT"] = "told";
        QCOMPARE(pushConfig(env).account, std::string("told"));
        // The project: the folder, its origin, or what it is told.
        QCOMPARE(config.project, std::string("workspace"));
        write(dir.filePath("workspace/.git/config"),
              "[core]\n\turl = no\n[remote \"fork\"]\n\turl = https://h/x/fork.git\n"
              "[remote \"origin\"]\n\tfetch = +refs\n\tURL = https://h/me/shop.git\n[branch \"b\"]\n\turl = no\n");
        QCOMPARE(pushConfig(env).project, std::string("shop"));
        // Any spaces or tabs between the section and the remote; the remote's case counts.
        for (const char *header : {"[remote  \"origin\"]", "[REMOTE\t\"origin\"]", "[remote \t \"origin\"]"}) {
            write(dir.filePath("workspace/.git/config"), QByteArray(header) + "\n\turl = https://h/me/spaced.git\n");
            QVERIFY2(pushConfig(env).project == "spaced", header);
        }
        for (const char *header : {"[remote\"origin\"]", "[remote \"Origin\"]", "[remotes \"origin\"]"}) {
            write(dir.filePath("workspace/.git/config"), QByteArray(header) + "\n\turl = https://h/me/spaced.git\n");
            QVERIFY2(pushConfig(env).project == "workspace", header);
        }
        write(dir.filePath("workspace/.git/config"),
              "[Remote \"origin\"] ; where it is from\n\turl = \"https://h/me/shop two.git\"  # moved\n");
        QCOMPARE(pushConfig(env).project, std::string("shop two"));
        // A linked worktree has its repository's origin, by either kind of path.
        write(dir.filePath("workspace/.git/worktrees/fix/commondir"), "../..\n");
        for (const QString &git : {dir.filePath("workspace"), QString("../workspace")}) {
            write(dir.filePath("fix/.git"), QString("gitdir: %1/.git/worktrees/fix\n").arg(git).toUtf8());
            set["ADJUTANT_WORKSPACE"] = toStd(dir.filePath("fix"));
            QCOMPARE(pushConfig(env).project, std::string("shop two"));
        }
        set["ALLOT_PROJECT"] = "told";
        // A key is used alone, and needs a machine: allot's, else Adjutant's.
        set["ALLOT_TOKEN_FILE"] = "/run/key";
        config = pushConfig(env);
        QCOMPARE(config.error, std::string());
        QCOMPARE(config.project, std::string("told"));
        QCOMPARE(config.hub.tokenFile, std::string("/run/key"));
        QVERIFY(config.hub.certFile.empty());
        QCOMPARE(config.machine, std::string("agent-1"));
        set.erase("ALLOT_MACHINE");
        QCOMPARE(pushConfig(env).machine, std::string("Display Name"));
        set.erase("ADJUTANT_AGENT_NAME");
        QVERIFY(pushConfig(env).error.find("ALLOT_MACHINE") != std::string::npos);
        for (const char *url : {"git@h:me/shop.git", "https://h/me/shop", "ssh://h/shop.git/", "shop"})
            QCOMPARE(toQt(Plain::nameInUrl(url)), GitWorkspace::nameInUrl(url));

        const auto native = pushSources(env);
        QCOMPARE(native.size(), std::size_t{1});
        QCOMPARE(native.front().provider, std::string("openai-chatgpt"));
        set.erase("ADJUTANT_STATE_DIR");
        QVERIFY(pushSources(env).empty());
        set["CLAUDE_CONFIG_DIR"] = "/state/claude";
        set["ADJUTANT_GEMINI_DIR"] = "/state/gemini";
        QCOMPARE(pushSources(env).size(), std::size_t{2});
    }

    // The caller's run is the transcripts' only when it is vouched that they
    // hold no other, and it is named. Adjutant's own ledger never gets it.
    void onlyAVouchedForRunIsGivenToTranscripts() {
        const std::map<std::string, std::string> hook{{"CLAUDE_CONFIG_DIR", "/state/claude"},
                                                      {"ADJUTANT_GEMINI_DIR", "/state/gemini"},
                                                      {"ADJUTANT_AGENT_ID", "agt_1"},
                                                      {"ADJUTANT_RUNTIME", "acp"},
                                                      {"FLOW_TEAM_ID", "tm_1"},
                                                      {"FLOW_PROJECT_ID", "prj_1"},
                                                      {"FLOW_INSTANCE_ID", "ins_1"},
                                                      {"FLOW_WORK_ITEM_ID", "wi_1"},
                                                      {"FLOW_WORKER_RUN_ID", "run_1"},
                                                      {"ALLOT_SINGLE_RUN", "1"}};
        std::map<std::string, std::string> set = hook;
        const Environment env = [&set](const std::string &name) {
            const auto found = set.find(name);
            return found == set.end() ? std::string() : found->second;
        };
        const QTemporaryDir state;
        QVERIFY(QDir(state.path()).mkpath("usage"));
        set["ADJUTANT_STATE_DIR"] = toStd(state.path());
        const std::vector<PushSource> sources = pushSources(env);
        QCOMPARE(sources.size(), std::size_t{3});
        for (const std::size_t transcripts : {std::size_t{0}, std::size_t{1}}) {
            const UsageAttribution &run = sources[transcripts].attribution;
            QCOMPARE(run.agentId, std::string("agt_1"));
            QCOMPARE(run.runtime, std::string("adjutant-acp"));
            QCOMPARE(run.flowTeamId, std::string("tm_1"));
            QCOMPARE(run.flowProjectId, std::string("prj_1"));
            QCOMPARE(run.flowInstanceId, std::string("ins_1"));
            QCOMPARE(run.flowWorkItemId, std::string("wi_1"));
            QCOMPARE(run.flowWorkerRunId, std::string("run_1"));
            QVERIFY(run.turnId.empty());
        }
        QCOMPARE(sources[2].provider, std::string("openai-chatgpt"));
        QVERIFY(sources[2].attribution.empty());

        for (const char *runtime : {"adjutant-acp", "adjutant-native", ""}) {
            set["ADJUTANT_RUNTIME"] = runtime;
            QCOMPARE(singleRun(env).runtime, std::string(runtime));
        }
        for (const char *vouched : {"", "0", "true", "yes", "1 ", "11"}) {
            set = hook;
            set["ALLOT_SINGLE_RUN"] = vouched;
            QVERIFY2(singleRun(env).empty(), vouched);
        }
        for (const PushSource &source : pushSources(env))
            QVERIFY(source.attribution.empty());
    }

    // A machine that lasts has one agent and no worker run: its transcripts are
    // the agent's, and Flow names left in its environment are nobody's.
    void aPersistentAgentIsGivenToItsTranscriptsWithoutFlow() {
        const std::map<std::string, std::string> hook{{"CLAUDE_CONFIG_DIR", "/state/claude"},
                                                      {"ADJUTANT_GEMINI_DIR", "/state/gemini"},
                                                      {"ADJUTANT_AGENT_ID", "agt_lead"},
                                                      {"ADJUTANT_RUNTIME", "acp"}};
        std::map<std::string, std::string> set = hook;
        const Environment env = [&set](const std::string &name) {
            const auto found = set.find(name);
            return found == set.end() ? std::string() : found->second;
        };
        const QTemporaryDir state;
        QVERIFY(QDir(state.path()).mkpath("usage"));
        const auto isTheAgentsAlone = [&env] {
            const std::vector<PushSource> sources = pushSources(env);
            QCOMPARE(sources.size(), std::size_t{3});
            for (const std::size_t transcripts : {std::size_t{0}, std::size_t{1}}) {
                const UsageAttribution &agent = sources[transcripts].attribution;
                QCOMPARE(agent.agentId, std::string("agt_lead"));
                QCOMPARE(agent.runtime, std::string("adjutant-acp"));
                QVERIFY(agent.flowTeamId.empty());
                QVERIFY(agent.flowProjectId.empty());
                QVERIFY(agent.flowInstanceId.empty());
                QVERIFY(agent.flowWorkItemId.empty());
                QVERIFY(agent.flowWorkerRunId.empty());
                QVERIFY(agent.turnId.empty());
            }
            QCOMPARE(sources[2].provider, std::string("openai-chatgpt"));
            QVERIFY(sources[2].attribution.empty());
        };
        set["ADJUTANT_STATE_DIR"] = toStd(state.path());
        isTheAgentsAlone();
        for (const char *name : {"FLOW_TEAM_ID", "FLOW_PROJECT_ID", "FLOW_INSTANCE_ID", "FLOW_WORK_ITEM_ID"})
            set[name] = "stale";
        isTheAgentsAlone();
        set["ALLOT_SINGLE_RUN"] = "1";
        isTheAgentsAlone();

        // A runtime alone names nobody.
        set["ADJUTANT_AGENT_ID"] = "";
        QVERIFY(singleRun(env).empty());
        set.erase("ALLOT_SINGLE_RUN");
        QVERIFY(singleRun(env).empty());
    }

    void headlessAllotIsSetUpByItsEnvironment() {
        std::map<std::string, std::string> set;
        const Environment env = [&set](const std::string &name) {
            const auto found = set.find(name);
            return found == set.end() ? std::string() : found->second;
        };
        QVERIFY(headlessConfig(env).error.find("ALLOT_HUB_URL") != std::string::npos);
        set["ALLOT_HUB_URL"] = "http://allot.example";
        QVERIFY(headlessConfig(env).error.find("https://") != std::string::npos);
        set["ALLOT_HUB_URL"] = "https://allot.example//";
        QVERIFY(headlessConfig(env).error.find("ALLOT_CLIENT_CERT") != std::string::npos);
        // Adjutant's names stand in for allot's own, which win.
        set["ADJUTANT_TLS_CERT"] = "/tls/cert";
        set["ADJUTANT_TLS_KEY"] = "/tls/key";
        set["ADJUTANT_TLS_CA"] = "/tls/ca";
        HeadlessConfig config = headlessConfig(env);
        QCOMPARE(config.error, std::string());
        QCOMPARE(config.hub.url, std::string("https://allot.example"));
        QCOMPARE(config.hub.certFile, std::string("/tls/cert"));
        QCOMPARE(config.hub.caFile, std::string("/tls/ca"));
        set["ALLOT_CLIENT_CERT"] = "/own/cert";
        set["ALLOT_CA_CERT"] = "/own/ca";
        config = headlessConfig(env);
        QCOMPARE(config.hub.certFile, std::string("/own/cert"));
        QCOMPARE(config.hub.keyFile, std::string("/tls/key"));
        QCOMPARE(config.hub.caFile, std::string("/own/ca"));
        QVERIFY(config.provider.empty() && config.account.empty());
        // A key is used alone; a provider and an account may be named.
        set["ALLOT_TOKEN_FILE"] = "/run/key";
        set["ALLOT_PROVIDER"] = "p";
        set["ALLOT_ACCOUNT"] = "a";
        config = headlessConfig(env);
        QCOMPARE(config.error, std::string());
        QCOMPARE(config.hub.tokenFile, std::string("/run/key"));
        QVERIFY(config.hub.certFile.empty() && config.hub.keyFile.empty());
        QCOMPARE(config.provider, std::string("p"));
        QCOMPARE(config.account, std::string("a"));
        set["ALLOT_HUB_URL"] = "http://127.0.0.1:17300/";
        QCOMPARE(headlessConfig(env).error, std::string());
        QCOMPARE(headlessConfig(env).hub.url, std::string("http://127.0.0.1:17300"));
    }

    void headlessAllotReadsItsCommandLine() {
        using Headless::parseArgs;
        Headless::Args args = parseArgs({"status", "--fleet", "--json", "--provider", "p", "--all", "--account", "a"});
        QCOMPARE(args.words, std::vector<std::string>{"status"});
        QVERIFY(args.json && args.all && !args.help && !args.version);
        QCOMPARE(args.provider, std::string("p"));
        QCOMPARE(args.account, std::string("a"));
        QVERIFY(args.error.empty());
        args = parseArgs({"--json", "hub", "pools"});
        QCOMPARE(args.words, (std::vector<std::string>{"hub", "pools"}));
        QVERIFY(args.json);
        QVERIFY(parseArgs({"-h"}).help && parseArgs({"--help"}).help && parseArgs({"--version"}).version);
        // Only the first mistake is told, and a value is never taken for a command.
        args = parseArgs({"status", "--bogus", "--account"});
        QCOMPARE(args.error, std::string("Unknown option --bogus"));
        QCOMPARE(parseArgs({"status", "--account"}).error, std::string("--account needs a value"));
        QCOMPARE(parseArgs({"--provider", "status"}).words, std::vector<std::string>());
    }

    void headlessAllotShowsWhatTheHubSays() {
        const std::string status =
            R"({"windows": [{"id": "fake.week", "label": "Week", "primary": true},)"
            R"({"id": "fake.day", "label": "Day"}], "fake.week": {"percent": 42.25}, "fake.day": {},)"
            R"("projects": [{"path": "shop", "fake.week": {"percent": 7}}, {"path": "blog"}]})";
        QCOMPARE(Headless::statusText(status, false), std::string("  Week          42.2%\n  Day           –\n"));
        QCOMPARE(Headless::statusText(status, true), std::string("  Week          42.2%\n  Day           –\n\n"
                                                                 "  shop                          7.0%\n"
                                                                 "  blog                          –\n"));
        const std::string pools = R"({"recommended": "p-b", "pools": [)"
                                  R"({"id": "p-a", "headroom": 10, "tightest": "fake.day", "fresh": false},)"
                                  R"({"id": "p-b", "headroom": 55.55, "tightest": "fake.week", "fresh": true}]})";
        QCOMPARE(Headless::poolsText(pools), std::string("  p-a                 10.0% left (fake.day)  stale\n"
                                                         "* p-b                 55.5% left (fake.week)\n"));
        QVERIFY(Headless::poolsText(R"({"pools": []})").find("No pools yet") == 0);
        // An estimate from a token cap says that it is one, in both lists.
        const std::string estimated =
            R"({"id": "x-demo", "headroom": 25, "tightest": "x.5h", "fresh": true, "limited": false, "windows": [)"
            R"({"window": "x.5h", "label": "Last 5 hours", "tokens": 600, "estimated": true, "percent": 75, "remaining": 25},)"
            R"({"window": "x.7d", "label": "Last 7 days", "tokens": 900, "estimated": false, "percent": null}]})";
        QCOMPARE(Headless::poolsText(R"({"recommended": null, "pools": [)" + estimated + "]}"),
                 std::string("  x-demo              25.0% left (x.5h, estimated)\n"
                             "    x.5h              600 tokens, about 25.0% left\n"
                             "    x.7d              900 tokens\n"));
        QCOMPARE(Headless::statusText(R"({"windows": [], "projects": [], "pool": )" + estimated + "}", false),
                 std::string("  Last 5 hours  600 tokens, about 75.0% used (estimated)\n"
                             "  Last 7 days   900 tokens\n"));
        // A pool of more than one window lists each, so an untouched one shows
        // beside the tightest; a pool of one window stays one line.
        const std::string agy =
            R"({"recommended": "agy-main", "pools": [{"id": "agy-main", "headroom": 27.4,)"
            R"("tightest": "agy.gemini.weekly", "fresh": true, "windows": [)"
            R"({"window": "agy.gemini.weekly", "remaining": 27.4, "active": true, "resetsAt": 5},)"
            R"({"window": "agy.other.weekly", "remaining": 100, "active": false, "resetsAt": null}]},)"
            R"({"id": "p-one", "headroom": 50, "tightest": "fake.week", "fresh": true,)"
            R"("windows": [{"window": "fake.week", "remaining": 50, "active": true}]}]})";
        QCOMPARE(Headless::poolsText(agy), std::string("* agy-main            27.4% left (agy.gemini.weekly)\n"
                                                       "    agy.gemini.weekly 27.4% left\n"
                                                       "    agy.other.weekly  100.0% left  idle\n"
                                                       "  p-one               50.0% left (fake.week)\n"));
        QCOMPARE(Headless::isoTime(1766064722125), std::string("2025-12-18T13:32:02Z"));
        QCOMPARE(Headless::isoTime(0), std::string("1970-01-01T00:00:00Z"));

        // Freshness goes last, so it counts over a member of the same name.
        QCOMPARE(Headless::withFreshness("{}", false, 0, {}),
                 std::string(R"({"fleet":true,"stale":false,"fetchedAt":"1970-01-01T00:00:00Z"})"));
        const std::string stale = Headless::withFreshness(" {\"fleet\": false} \n", true, 0, "down \"now\"");
        const QJsonObject read = QJsonDocument::fromJson(QByteArray::fromStdString(stale)).object();
        QCOMPARE(read.value("fleet").toBool(), true);
        QCOMPARE(read.value("staleReason").toString(), QString("down \"now\""));
        QCOMPARE(Headless::withFreshness("not json", false, 0, {}), std::string("not json"));
        const QJsonObject accounts =
            QJsonDocument::fromJson(QByteArray::fromStdString(Headless::accountsJson({"a", "b\"c"}, "b\"c"))).object();
        QCOMPARE(accounts.value("active").toString(), QString("b\"c"));
        QCOMPARE(accounts.value("accounts").toArray().at(1).toObject().value("active").toBool(), true);
        QCOMPARE(accounts.value("accounts").toArray().at(0).toObject().value("name").toString(), QString("a"));
        QCOMPARE(Headless::errorJson("no \"hub\""), std::string("{\"ok\":false,\"error\":\"no \\\"hub\\\"\"}"));
    }

    void headlessAllotReadsTheHubsAnswers() {
        QCOMPARE(fleetFetchOf(200, " {\"pools\": []}", {}).kind, FleetFetch::Kind::Ok);
        QCOMPARE(fleetFetchOf(200, "[]", {}).kind, FleetFetch::Kind::Unreachable);
        const FleetFetch refused = fleetFetchOf(404, R"({"error": "No such account"})", {});
        QCOMPARE(refused.kind, FleetFetch::Kind::Refused);
        QCOMPARE(refused.error, std::string("The hub answered 404: No such account"));
        QCOMPARE(fleetFetchOf(503, "busy", {}).kind, FleetFetch::Kind::Unreachable);
        QCOMPARE(fleetFetchOf(503, "busy", {}).error, std::string("The hub answered 503"));
        const FleetFetch none = fleetFetchOf(0, {}, "Can't reach the hub at x: refused");
        QCOMPARE(none.kind, FleetFetch::Kind::Unreachable);
        QCOMPARE(none.error, std::string("Can't reach the hub at x: refused"));
        // A pool that names no provider or no account is skipped.
        const std::vector<FleetPoolRef> refs =
            poolRefsIn(R"({"pools": [{"id": "p-a", "provider": "p", "account": "a"}, {"id": "q-b"},)"
                       R"({"id": "r", "provider": "p"}, {"id": "s", "account": "a"}]})");
        QCOMPARE(refs.size(), std::size_t{1});
        QCOMPARE(refs.front().account, std::string("a"));
        QCOMPARE(refs.front().provider, std::string("p"));
        QVERIFY(poolRefsIn(R"({"pools":[{"id":"bad"}]})").empty());
        QVERIFY(poolRefsIn("not json").empty());
        // A control character must be escaped in JSON: a hub that doesn't escape it isn't answering JSON.
        QCOMPARE(fleetFetchOf(200, "{\"pools\": [{\"id\": \"a\nb\"}]}", {}).kind, FleetFetch::Kind::Unreachable);
        QCOMPARE(fleetFetchOf(200, R"({"pools": [{"id": "a\nb\u0001"}]})", {}).kind, FleetFetch::Kind::Ok);
        QCOMPARE(percentEncoded("a b&c=d/é~._-Z9"), std::string("a%20b%26c%3Dd%2F%C3%A9~._-Z9"));
    }

    void headlessAllotRunsItsCommands() {
        FakeHubReader hub;
        hub.fleet.poolsPayload = R"({"pools": [{"id": "fake-solo", "provider": "fake", "account": "solo"},)"
                                 R"({"id": "fake-team", "provider": "fake", "account": "team"}]})";
        hub.fleet.poolRefs = {{"fake-solo", "fake", "solo"}, {"fake-team", "fake", "team"}};
        hub.fleet.statuses[{"fake", "team"}] = R"({"account": {"id": "team"}, "windows": []})";
        hub.fleet.statuses[{"fake", "solo"}] = R"({"account": {"id": "solo"}, "windows": []})";
        HeadlessConfig config;
        config.hub.url = "https://hub.example";
        config.hub.tokenFile = "/run/key";
        FakeClock clock(1000);
        std::ostringstream output;
        std::ostringstream errors;
        const auto runWords = [&](const std::vector<std::string> &words) {
            output.str({});
            errors.str({});
            Headless::Context context(config, hub, clock, output, errors);
            context.version = "9.9.9";
            return Headless::run(Headless::parseArgs(words), context);
        };
        const auto run = [&](auto... words) { return runWords({std::string(words)...}); };

        QCOMPARE(run("--version"), Headless::Done);
        QCOMPARE(output.str(), std::string("allot 9.9.9\n"));
        QCOMPARE(run("--help"), Headless::Done);
        QVERIFY(output.str().find("hub pools") != std::string::npos);
        QCOMPARE(run(), Headless::NotSetUp);
        QVERIFY(errors.str().find("usage:") == 0);
        // What only the desktop allot does, told before any option is.
        for (const std::vector<std::string> &local :
             {std::vector<std::string>{"daemon", "--bogus"}, {"hub", "serve"}, {"hub"}, {"budgets"}, {"status", "x"}}) {
            QCOMPARE(runWords(local), Headless::NotSetUp);
            QVERIFY(errors.str().find("headless allot") != std::string::npos);
        }
        QCOMPARE(run("mcp", "--json"), Headless::NotSetUp);
        QVERIFY(output.str().find("{\"ok\":false") == 0);
        QCOMPARE(run("status", "--bogus"), Headless::NotSetUp);
        QVERIFY(errors.str().find("Unknown option --bogus") != std::string::npos);
        QCOMPARE(hub.fleet.asked(), 0);

        // The provider's first account when none is named, else the one named.
        config.provider = "fake";
        QCOMPARE(run("status"), Headless::Done);
        QCOMPARE(output.str(), std::string("Fleet: fake, account solo\n"));
        QCOMPARE(run("status", "--json", "--account", "team"), Headless::Done);
        const QJsonObject status = QJsonDocument::fromJson(QByteArray::fromStdString(output.str())).object();
        QCOMPARE(status.value("account").toObject().value("id").toString(), QString("team"));
        QCOMPARE(status.value("fleet").toBool(), true);
        QCOMPARE(status.value("fetchedAt").toString(), QString("1970-01-01T00:00:01Z"));
        config.account = "team";
        QCOMPARE(run("accounts"), Headless::Done);
        QCOMPARE(output.str(), std::string("Fleet: fake\n  solo\n* team\n"));
        QCOMPARE(run("status", "--account", "none"), Headless::Failed);
        QCOMPARE(errors.str(), std::string("allot: no such account\n"));
        config.account.clear();
        // With no provider named: the default when the hub has none of it, the hub's first.
        config.provider.clear();
        QVERIFY(headlessDefaultProvider() != "fake");
        QCOMPARE(run("status", "--json"), Headless::Done);
        QVERIFY(output.str().find("\"solo\"") != std::string::npos);
        QCOMPARE(run("accounts", "--provider", "other"), Headless::Done);
        QCOMPARE(output.str(), std::string("Fleet: other\n"));
        QCOMPARE(run("status", "--provider", "other"), Headless::Failed);
        QCOMPARE(errors.str(), std::string("allot: The hub has no account of other yet\n"));

        QCOMPARE(run("hub", "status"), Headless::Done);
        QCOMPARE(output.str(), std::string("Connected to https://hub.example\nThe hub answers\n"));
        QCOMPARE(run("hub", "pools", "--json"), Headless::Done);
        QCOMPARE(output.str(), hub.fleet.poolsPayload + "\n");
        hub.healthKind = FleetFetch::Kind::Unreachable;
        hub.fleet.kind = FleetFetch::Kind::Unreachable;
        QCOMPARE(run("hub", "status", "--json"), Headless::Failed);
        QCOMPARE(output.str(),
                 std::string(
                     "{\"configured\":true,\"url\":\"https://hub.example\",\"reachable\":false,\"error\":\"down\"}\n"));
        QCOMPARE(run("hub", "pools"), Headless::Failed);
        QCOMPARE(errors.str(), std::string("allot: down\n"));
        // Nothing kept: no older answer stands in.
        QCOMPARE(run("status", "--account", "team"), Headless::Failed);
        QCOMPARE(run("accounts", "--json"), Headless::Failed);
        QCOMPARE(output.str(), std::string(R"({"ok":false,"error":"down"})") + "\n");
        // A pool that names no provider (from a source that doesn't skip it) is never the provider asked for.
        hub.fleet.kind = FleetFetch::Kind::Ok;
        hub.fleet.poolsPayload = R"({"pools":[{"id":"bad"}]})";
        hub.fleet.poolRefs = {{"bad", "", ""}};
        QCOMPARE(run("status", "--json"), Headless::Failed);
        QCOMPARE(output.str(), "{\"ok\":false,\"error\":\"The hub has no account of "
                                   + std::string(headlessDefaultProvider()) + " yet\"}\n");
        QCOMPARE(run("accounts", "--json"), Headless::Done);
        const QJsonObject none = QJsonDocument::fromJson(QByteArray::fromStdString(output.str())).object();
        QVERIFY(none.value("accounts").toArray().isEmpty());
        hub.fleet.poolRefs = {{"bad", "fake", ""}};
        QCOMPARE(run("accounts", "--provider", "fake"), Headless::Done);
        QCOMPARE(output.str(), std::string("Fleet: fake\n"));
        // What isn't UTF-8 is never written into the JSON as it is.
        QCOMPARE(run("\xff", "--json"), Headless::NotSetUp);
        QVERIFY(output.str().find('\xff') == std::string::npos);
        QVERIFY(output.str().find("'\xEF\xBF\xBD' needs the desktop allot") != std::string::npos);
        QVERIFY(QJsonDocument::fromJson(QByteArray::fromStdString(output.str())).isObject());
        config.error = "set ALLOT_HUB_URL to the hub's address";
        QCOMPARE(run("hub", "status"), Headless::NotSetUp);
        QCOMPARE(errors.str(), "allot: " + config.error + "\n");
        QCOMPARE(run("--version"), Headless::Done);
    }

    void headlessAllotCarriesItsSkills() {
        const Headless::Skill read = Headless::skillIn("---\nname: a\ndescription: b: \"c\"\n---\n\nname: d\n");
        QCOMPARE(read.name, std::string("a"));
        QCOMPARE(read.description, std::string("b: \"c\""));
        QCOMPARE(Headless::skillIn("---\nname: a\n---\n\ndescription: d\n").description, std::string());
        QCOMPARE(Headless::skillIn("text\nname: a\n").name, std::string());
        QCOMPARE(Headless::skillsText({read, read}), std::string("a\tb: \"c\"\na\tb: \"c\"\n"));
        QCOMPARE(QJsonDocument::fromJson(QByteArray::fromStdString(Headless::skillsJson({read, read}))).array().size(),
                 qsizetype{2});
        QCOMPARE(Headless::skillsJson({}), std::string("[]"));

        // With no hub set up, and without asking one.
        FakeHubReader hub;
        HeadlessConfig config;
        config.error = "set ALLOT_HUB_URL to the hub's address";
        const FakeClock clock(1000);
        std::ostringstream output;
        std::ostringstream errors;
        const auto run = [&](const std::vector<std::string> &words) {
            output.str({});
            errors.str({});
            return Headless::run(Headless::parseArgs(words), Headless::Context(config, hub, clock, output, errors));
        };
        QCOMPARE(run({"skills"}), Headless::Done);
        QVERIFY(output.str().find("usage: allot skills") == 0);
        const std::vector<Headless::Skill> skills = Headless::skills();
        QVERIFY(!skills.empty());
        QCOMPARE(run({"skills", "list"}), Headless::Done);
        QCOMPARE(output.str(), Headless::skillsText(skills));
        QCOMPARE(run({"skills", "list", "--json"}), Headless::Done);
        QCOMPARE(output.str(), Headless::skillsJson(skills) + "\n");
        for (const Headless::Skill &skill : skills) {
            QVERIFY(!skill.name.empty() && !skill.description.empty());
            QCOMPARE(run({"skills", "show", skill.name}), Headless::Done);
            QCOMPARE(output.str(), skill.content);
            QCOMPARE(run({"skills", "show", skill.name, "--json"}), Headless::Done);
            const QJsonObject json = QJsonDocument::fromJson(QByteArray::fromStdString(output.str())).object();
            QCOMPARE(json.value("name").toString().toStdString(), skill.name);
            QCOMPARE(json.value("description").toString().toStdString(), skill.description);
            QCOMPARE(json.value("content").toString().toStdString(), skill.content);
        }
        for (const std::vector<std::string> &wrong : {std::vector<std::string>{"skills", "show", "nosuch"},
                                                      {"skills", "show"},
                                                      {"skills", "show", "a", "b"},
                                                      {"skills", "nosuch"},
                                                      {"skills", "list", "more"}}) {
            QCOMPARE(run(wrong), Headless::NotSetUp);
            QCOMPARE(output.str(), std::string());
            QVERIFY(errors.str().find("allot skills list") != std::string::npos);
        }
        QCOMPARE(run({"skills", "show", "nosuch", "--json"}), Headless::NotSetUp);
        QVERIFY(output.str().find("{\"ok\":false,\"error\":\"No skill is named 'nosuch'") == 0);
        QCOMPARE(run({"skills", "list", "--bogus"}), Headless::NotSetUp);
        QCOMPARE(hub.fleet.asked(), 0);
    }

    // A push goes out in batches, names each response's account and fills in
    // a reading's, and moves the cursor only when the hub took the batch.
    void pushingCatchesUpAndResumesAfterAFailure() {
        FakeOutbox outbox;
        FakeHubClient hub;
        for (int i = 0; i < 5; ++i)
            outbox.messages.push_back(
                Message{"msg_" + std::to_string(i), 100 + i, "allot", std::string("s1"), {}, {}, {}});
        outbox.readings = {poolReading("", "week", 40, 105)};
        const auto accountOf = [](const std::string &session, std::int64_t ts) {
            return session != "s1" ? "" : ts == 101 ? "main" : "work";
        };
        FakePushLock lock;
        PushService push({"p", "laptop", 2, 50}, lock, outbox, hub, accountOf);

        hub.down = true;
        PushService::Report report = push.push();
        QCOMPARE(report.error, std::string("down"));
        QCOMPARE(outbox.cursor.messages, std::int64_t{0});

        hub.down = false;
        report = push.push();
        QVERIFY(report.error.empty());
        QCOMPARE(report.messages, 5);
        QCOMPARE(report.readings, 1);
        QCOMPARE(report.batches, 3);
        QCOMPARE(hub.sent.front().machine, std::string("laptop"));
        // The session went to another account for one response, and back.
        QCOMPARE(hub.sent[0].messages[0].account, std::string("work"));
        QCOMPARE(hub.sent[0].messages[1].account, std::string("main"));
        QCOMPARE(hub.sent[1].messages[0].account, std::string("work"));
        QCOMPARE(hub.sent.front().readings.front().account, std::string(""));  // no session: unknown
        QCOMPARE(outbox.cursor.messages, std::int64_t{5});
        QCOMPARE(push.push().batches, 0);

        outbox.messages.push_back(Message{"msg_9", 200, "allot", {}, {}, {}, {}});
        outbox.cursorFails = true;
        QVERIFY(!push.push().error.empty());
        QCOMPARE(outbox.cursor.messages, std::int64_t{5});
    }

    // A push holds its provider's lock from before it reads the cursor until
    // after its last move, whether it catches up or stops on a failure, and
    // touches nothing while another push holds it.
    void aPushHoldsItsProvidersLockThroughout() {
        std::vector<std::string> calls;
        FakeOutbox outbox;
        FakeHubClient hub;
        FakePushLock lock;
        outbox.calls = &calls;
        lock.calls = &calls;
        for (int i = 0; i < 5; ++i)
            outbox.messages.push_back(Message{"msg_" + std::to_string(i), 100 + i, "allot", {}, {}, {}, {}});
        const auto accountOf = [](const std::string & /*session*/, std::int64_t /*ts*/) { return std::string(); };
        PushService push({"p", "laptop", 2, 50}, lock, outbox, hub, accountOf);

        QCOMPARE(push.push().batches, 3);
        QVERIFY((calls
                 == std::vector<std::string>{"lock", "cursor", "pending", "set", "pending", "set", "pending", "set",
                                             "pending", "unlock"}));
        QVERIFY(lock.held.empty());

        outbox.messages.push_back(Message{"msg_8", 200, "allot", {}, {}, {}, {}});
        outbox.messages.push_back(Message{"msg_9", 201, "allot", {}, {}, {}, {}});
        hub.down = true;
        calls.clear();
        QCOMPARE(push.push().error, std::string("down"));
        QVERIFY((calls == std::vector<std::string>{"lock", "cursor", "pending", "unlock"}));

        hub.down = false;
        outbox.cursorFails = true;
        calls.clear();
        QVERIFY(!push.push().error.empty());
        QVERIFY((calls == std::vector<std::string>{"lock", "cursor", "pending", "set", "unlock"}));
        outbox.cursorFails = false;

        // Another push holds it: nothing is read, sent or moved.
        const std::size_t sent = hub.sent.size();
        lock.held.insert("p");
        calls.clear();
        const PushService::Report report = push.push();
        QVERIFY(!report.error.empty());
        QCOMPARE(report.batches, 0);
        QVERIFY(calls.empty());
        QCOMPARE(hub.sent.size(), sent);
        lock.held.clear();
        lock.refused = true;
        QVERIFY(!push.push().error.empty());
        QVERIFY(calls.empty());
        QCOMPARE(outbox.cursor.messages, std::int64_t{5});
    }

    // The lock files: one per provider, in a private folder made if needed;
    // one push holds a provider's while another (another process) waits.
    void pushLockFilesKeepOnePushPerProvider() {
        const QTemporaryDir dir;
        const std::string folder = toStd(dir.filePath("state/allot"));
        Plain::PushLockFiles second(folder, std::chrono::milliseconds{0});
        {
            Plain::PushLockFiles first(folder, std::chrono::milliseconds{0});
            QVERIFY(first.lock("p"));
            QVERIFY(!second.lock("p"));
            QVERIFY(!first.lock("p"));
            // Another provider's push goes ahead.
            QVERIFY(second.lock("q"));
        }
        QVERIFY(second.lock("p"));
        QVERIFY(QFileInfo::exists(dir.filePath("state/allot/push-p.lock")));
        Plain::PushLockFiles third(folder, std::chrono::milliseconds{0});
        QVERIFY(!third.lock("p"));
        second.unlock("p");
        QVERIFY(third.lock("p"));

        // No folder can be made where a file is.
        QFile file(dir.filePath("file"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        QVERIFY(!Plain::PushLockFiles(toStd(dir.filePath("file/x")), std::chrono::milliseconds{0}).lock("p"));
    }

    // This machine's outbox numbers rows as stored, names projects by their
    // keys, and keeps a cursor per provider.
    void theOutboxNamesProjectsByKey() {
        const QTemporaryDir dir;
        SqliteStore store(dir.filePath("allot.db"));
        ScanBatch batch;
        batch.provider = "p";
        batch.path = "/t/a.jsonl";
        batch.messages = {Message{"msg_1", 10, "/w/shop", std::string("s1"), {}, {}, {}}};
        QCOMPARE(store.commit(batch), 1);
        QVERIFY(store.addProjectKeys({{"/w/shop", "shop"}}));
        QVERIFY(store.insertReading(poolReading("main", "week", 40, 10)));
        Outgoing rows = store.pending("p", {}, 10);
        QCOMPARE(rows.messages.size(), std::size_t{1});
        QCOMPARE(rows.messages.front().second.project, std::string("shop"));
        QCOMPARE(rows.readings.size(), std::size_t{1});
        PushCursor cursor = store.pushCursor("p");
        cursor.messages = rows.messages.front().first;
        cursor.readings = rows.readings.front().first;
        QVERIFY(store.setPushCursor("p", cursor));
        rows = store.pending("p", store.pushCursor("p"), 10);
        QVERIFY(rows.messages.empty() && rows.readings.empty());
        QCOMPARE(store.pushCursor("other").messages, std::int64_t{0});
    }

    // Usage the hub has under a wrong project key is sent again when the key
    // is put right, and the hub moves it, shares and all.
    void aRepairedProjectKeyReachesTheHub() {
        const QTemporaryDir dir;
        SqliteStore store(dir.filePath("allot.db"));
        ScanBatch batch;
        batch.provider = "p";
        batch.path = "/t/a.jsonl";
        batch.messages = {Message{"msg_1", 10, "/w/blog", std::string("s1"), {}, {}, {}},
                          Message{"msg_2", 20, "/w/shop", std::string("s2"), {}, {}, {}},
                          Message{"msg_3", 30, "/w/late", std::string("s3"), {}, {}, {}}};
        QCOMPARE(store.commit(batch), 3);
        QVERIFY(store.addProjectKeys({{"/w/blog", "blog"}, {"/w/shop", "w"}}));
        SqliteStore hubDb(dir.filePath("hub.db"));
        SqliteHub hub(hubDb);
        const auto push = [&hub](const Outgoing &rows) {
            IngestBatch sent;
            sent.machine = "laptop";
            for (const auto &[row, message] : rows.messages)
                sent.messages.push_back({"p", message, "main"});
            return hub.ingest(sent, 100);
        };
        const auto projects = [&hubDb] {
            const std::vector<Message> rows = hubDb.messages("p", 0);
            std::vector<std::string> found;
            found.reserve(rows.size());
            for (const Message &m : rows)
                found.push_back(m.project);
            return found;
        };

        // A path without a key stays here, as the hub never gets a path.
        PushCursor cursor = store.pushCursor("p");
        Outgoing rows = store.pending("p", cursor, 10);
        QCOMPARE(rows.messages.size(), std::size_t{2});
        QVERIFY(push(rows));
        QVERIFY((projects() == std::vector<std::string>{"blog", "w"}));
        cursor.messages = rows.messages.back().first;
        QVERIFY(store.setPushCursor("p", cursor));
        const std::int64_t shares = hubDb.shareGeneration("p");
        QVERIFY(push(rows));
        QCOMPARE(hubDb.shareGeneration("p"), shares);

        // The key is put right while a push is under way: that push can't
        // move the cursor, and the next one starts at the project's first message.
        QVERIFY(store.repairProjectKeys({{"/w/shop", "shop"}}));
        QVERIFY(!store.setPushCursor("p", cursor));
        cursor = store.pushCursor("p");
        rows = store.pending("p", cursor, 10);
        QCOMPARE(rows.messages.size(), std::size_t{1});
        QCOMPARE(rows.messages.front().second.project, std::string("shop"));
        QVERIFY(push(rows));
        QVERIFY((projects() == std::vector<std::string>{"blog", "shop"}));
        QVERIFY(hubDb.shareGeneration("p") > shares);

        // The path that had no key is sent once it has one, though the cursor was past it.
        cursor.messages = 1000;
        QVERIFY(store.setPushCursor("p", cursor));
        QVERIFY(store.addProjectKeys({{"/w/late", "late"}}));
        rows = store.pending("p", store.pushCursor("p"), 10);
        QCOMPARE(rows.messages.size(), std::size_t{1});
        QCOMPARE(rows.messages.front().second.project, std::string("late"));
    }

    // The budgets live in the database's settings: written whole, read back,
    // and nothing to read or write until the database is attached.
    void budgetSettingsKeepBudgetsInTheDatabase() {
        const QTemporaryDir dir;
        BudgetSettings settings(dir.filePath("budgets.json"));
        Budgets budgets;
        QVERIFY(!settings.load(budgets).ok());
        QVERIFY(!settings.save(budgets).ok());

        SqliteStore store(dir.filePath("allot.db"));
        settings.attach(&store);
        QVERIFY(settings.load(budgets).ok());
        QVERIFY(budgets.all().empty());
        budgets.set("app", Budget::of({{"weekly", 25}}));
        budgets.setName("app", "Payments");
        QVERIFY(settings.save(budgets).ok());
        Budgets loaded;
        QVERIFY(settings.load(loaded).ok());
        QCOMPARE(loaded.get("app").share("weekly"), 25.0);
        QVERIFY(loaded == budgets);
        QVERIFY(!QFile::exists(dir.filePath("budgets.json")));
    }

    // Budgets never stored are none; a settings table that can't be read is
    // a failure, not an empty set of budgets.
    void budgetSettingsFailWhenTheDatabaseCantBeRead() {
        const QTemporaryDir dir;
        SqliteStore store(dir.filePath("allot.db"));
        BudgetSettings settings(dir.filePath("budgets.json"));
        settings.attach(&store);
        Budgets absent;
        QVERIFY(settings.load(absent).ok());
        QVERIFY(absent.all().empty());
        std::optional<QString> value = QString("left over");
        QVERIFY(store.readSetting("budgets", value).ok());
        QVERIFY(!value);

        QSqlQuery q(store.db());
        QVERIFY(q.exec("DROP TABLE settings"));
        Budgets unread;
        QVERIFY(!settings.load(unread).ok());
        QVERIFY(!store.readSetting("budgets", value).ok());
        QVERIFY(!value);
        QVERIFY(!store.setting("budgets"));
    }

    // A budgets file is taken in once, replacing what was stored, and moved
    // aside; one that can't be read is left alone, and so are the budgets.
    void budgetSettingsTakeInABudgetsFile() {
        const QTemporaryDir dir;
        const QString file = dir.filePath("budgets.json");
        SqliteStore store(dir.filePath("allot.db"));
        BudgetSettings settings(file);
        settings.attach(&store);
        Budgets stored;
        stored.set("old", Budget::of({{"weekly", 5}}));
        QVERIFY(settings.save(stored).ok());

        Budgets fromFile;
        fromFile.set("/work/app", Budget::of({{"weekly", 30}}));
        QVERIFY(saveBudgets(fromFile, file));
        Budgets loaded;
        QVERIFY(settings.load(loaded).ok());
        QVERIFY(loaded == fromFile);
        QVERIFY(!QFile::exists(file));
        QVERIFY(QFile::exists(file + ".imported"));

        QFile bad(file);
        QVERIFY(bad.open(QIODevice::WriteOnly));
        bad.write("{");
        bad.close();
        Budgets unread;
        QVERIFY(!settings.load(unread).ok());
        QVERIFY(QFile::exists(file));
        QVERIFY(QFile::remove(file));
        Budgets after;
        QVERIFY(settings.load(after).ok());
        QVERIFY(after == fromFile);
    }

    // Three projects with usage (storefront and its old folder, and api),
    // and a reading, for the rename and merge tests.
    static Report projectsReport(QTemporaryDir &dir, const Budgets &budgets, SqliteStore **keep = nullptr) {
        const QString projects = dir.filePath("projects");
        const QDateTime now = QDateTime::fromString("2026-11-27T12:00:00Z", Qt::ISODate);
        write(projects + "/-work-storefront/s.jsonl",
              assistantLine("m1", "2026-11-27T11:00:00.000Z", 3000, "/work/storefront"));
        write(projects + "/-work-old-storefront/s.jsonl",
              assistantLine("m2", "2026-11-27T11:00:00.000Z", 1000, "/work/old-storefront"));
        write(projects + "/-work-api/s.jsonl", assistantLine("m3", "2026-11-27T11:00:00.000Z", 2000, "/work/api"));
        static SqliteStore *store = nullptr;
        delete store;
        store = new SqliteStore(dir.filePath("allot.db"));
        Scan(*store, projects).scanAll();
        ReadingService(*store, "claude")
            .record({reading(now.toMSecsSinceEpoch() - Hour, "weekly", 60, now.toMSecsSinceEpoch() + (24 * Hour),
                             "omarchy")});
        if (keep)
            *keep = store;
        return ReportService(ClaudeProvider(), *store, *store, ProjectNames(GitWorkspace()),
                             FakeClock(now.toMSecsSinceEpoch()))
            .build(budgets);
    }

    void renamesAndClearsAName() {
        QTemporaryDir dir;
        Budgets budgets;
        budgets.set("/work/api", Budget::of({{"weekly", 30}}));
        const Report before = projectsReport(dir, budgets);
        QCOMPARE(before.find("/work/api")->name, QString("api"));
        QVERIFY(!before.find("/work/api")->renamed);

        budgets.setName("/work/api", "  payments ");
        QVERIFY(saveBudgets(budgets, dir.filePath("budgets.json")));
        Budgets loaded;
        QVERIFY(loadBudgets(loaded, dir.filePath("budgets.json")));
        QCOMPARE(loaded.name("/work/api"), QString("payments"));
        const Report named = projectsReport(dir, loaded);
        const ProjectUsage *p = named.find("/work/api");
        QCOMPARE(p->name, QString("payments"));
        QVERIFY(p->renamed);
        QCOMPARE(projectJson(named, *p).value("name").toString(), QString("payments"));
        // The budget and history are untouched.
        QCOMPARE(p->usage("weekly").budget, 30.0);
        QCOMPARE(p->usage("weekly").percent, before.find("/work/api")->usage("weekly").percent);
        QCOMPARE(p->total.output, before.find("/work/api")->total.output);

        loaded.setName("/work/api", "");
        QCOMPARE(projectsReport(dir, loaded).find("/work/api")->name, QString("api"));
        QVERIFY(!budgetsJson(loaded).contains("names"));
    }

    void mergeFoldsUsageAndBudgets() {
        QTemporaryDir dir;
        Budgets budgets;
        const Report split = projectsReport(dir, budgets);
        const double old = split.find("/work/old-storefront")->usage("weekly").percent;
        const double current = split.find("/work/storefront")->usage("weekly").percent;
        QVERIFY(old > 0 && current > 0);

        budgets.set("/work/old-storefront", Budget::of({{"weekly", 25}}));
        QVERIFY(!budgets.merge("/work/old-storefront", "/work/storefront").has_value());
        const Report merged = projectsReport(dir, budgets);
        QCOMPARE(merged.projects.size(), 2);
        const ProjectUsage *s = merged.find("/work/storefront");
        QVERIFY(qAbs(s->usage("weekly").percent - (old + current)) < 1e-6);
        QCOMPARE(s->total.output,
                 split.find("/work/storefront")->total.output + split.find("/work/old-storefront")->total.output);
        QCOMPARE(s->merged, std::vector<std::string>{"/work/old-storefront"});
        // The target had no budget, so the merged project's carries over.
        QCOMPARE(s->usage("weekly").budget, 25.0);
        // A merged path, and anything under it, is its target.
        QCOMPARE(merged.find("/work/old-storefront")->path, QString("/work/storefront"));
        QCOMPARE(merged.find("/work/old-storefront/src")->path, QString("/work/storefront"));
        // Other projects are unaffected.
        QCOMPARE(merged.find("/work/api")->usage("weekly").percent, split.find("/work/api")->usage("weekly").percent);
    }

    void mergeTargetBudgetWins() {
        QTemporaryDir dir;
        Budgets budgets;
        budgets.set("/work/old-storefront", Budget::of({{"weekly", 25}, {"session", 5}}));
        budgets.set("/work/storefront", Budget::of({{"weekly", 40}}));
        QVERIFY(!budgets.merge("/work/old-storefront", "/work/storefront").has_value());
        QCOMPARE(budgets.effective("/work/old-storefront").share("weekly"), 40.0);
        QCOMPARE(budgets.effective("/work/storefront").share("session"), -1.0);
        const Report r = projectsReport(dir, budgets);
        QCOMPARE(r.find("/work/old-storefront")->usage("weekly").budget, 40.0);
        // The merged project's session share (5) doesn't leak in; the window
        // would follow the target's weekly one, but this account has no reading of it.
        QCOMPARE(r.find("/work/old-storefront")->usage("session").budget, -1.0);
        // The merged project's own budget is kept for an unmerge.
        QCOMPARE(budgets.get("/work/old-storefront").share("weekly"), 25.0);
    }

    void unmergeRestoresTheSplit() {
        QTemporaryDir dir;
        Budgets budgets;
        budgets.set("/work/old-storefront", Budget::of({{"weekly", 25}}));
        budgets.setName("/work/storefront", "shop");
        const Report before = projectsReport(dir, budgets);
        const QJsonObject snapshot = budgetsJson(budgets);
        QVERIFY(!budgets.merge("/work/old-storefront", "/work/storefront").has_value());
        QVERIFY(saveBudgets(budgets, dir.filePath("budgets.json")));
        Budgets loaded;
        QVERIFY(loadBudgets(loaded, dir.filePath("budgets.json")));
        QCOMPARE(loaded.resolve("/work/old-storefront"), QString("/work/storefront"));
        loaded.unmerge("/work/old-storefront");
        QCOMPARE(budgetsJson(loaded), snapshot);
        const Report after = projectsReport(dir, loaded);
        QCOMPARE(after.projects.size(), before.projects.size());
        for (const char *path : {"/work/storefront", "/work/old-storefront", "/work/api"}) {
            QCOMPARE(after.find(path)->usage("weekly").percent, before.find(path)->usage("weekly").percent);
            QCOMPARE(after.find(path)->usage("weekly").budget, before.find(path)->usage("weekly").budget);
            QCOMPARE(after.find(path)->name, before.find(path)->name);
        }
    }

    void mergesChainAndKeepTheTargetsName() {
        QTemporaryDir dir;
        Budgets budgets;
        budgets.setName("/work/api", "payments");
        budgets.set("/work/old-storefront", Budget::of({{"weekly", 10}}));
        QVERIFY(!budgets.merge("/work/old-storefront", "/work/storefront").has_value());
        QVERIFY(!budgets.merge("/work/storefront", "/work/api").has_value());
        QCOMPARE(budgets.resolve("/work/old-storefront"), QString("/work/api"));
        QCOMPARE(budgets.mergedInto("/work/api"),
                 (std::vector<std::string>{"/work/old-storefront", "/work/storefront"}));
        const Report r = projectsReport(dir, budgets);
        QCOMPARE(r.projects.size(), 1);
        QCOMPARE(r.projects.front().name, std::string("payments"));
        QCOMPARE(r.find("/work/old-storefront/x")->path, QString("/work/api"));
        QCOMPARE(r.projects.front().usage("weekly").budget, 10.0);
        // Together they hold all of the plan's 60% the projects explain.
        QVERIFY(qAbs(r.projects.front().usage("weekly").percent - 60) < 1e-6);
    }

    // The budget that governs a target is the first merged one, not the
    // alphabetically first: a later merge must not swap it.
    void laterMergeDoesNotChangeTheGoverningBudget() {
        const QTemporaryDir dir;
        Budgets budgets;
        budgets.set("/work/z", Budget::of({{"weekly", 40}}));
        budgets.set("/work/a", Budget::of({{"weekly", 25}}));
        QVERIFY(!budgets.merge("/work/z", "/work/target").has_value());
        QCOMPARE(budgets.effective("/work/target").share("weekly"), 40.0);
        QVERIFY(!budgets.merge("/work/a", "/work/target").has_value());
        QCOMPARE(budgets.effective("/work/target").share("weekly"), 40.0);
        QCOMPARE(budgets.governing("/work/target"), QString("/work/z"));
        QCOMPARE(budgets.mergedInto("/work/target"), (std::vector<std::string>{"/work/z", "/work/a"}));
        QCOMPARE(budgets.effective("/work/a").share("weekly"), 40.0);
        // The order survives a save and load.
        QVERIFY(saveBudgets(budgets, dir.filePath("budgets.json")));
        Budgets loaded;
        QVERIFY(loadBudgets(loaded, dir.filePath("budgets.json")));
        QCOMPARE(loaded.effective("/work/target").share("weekly"), 40.0);
        // The target's own budget still beats both.
        loaded.set("/work/target", Budget::of({{"weekly", 10}}));
        QCOMPARE(loaded.effective("/work/target").share("weekly"), 10.0);

        // The other order: a first, so a governs.
        Budgets other;
        other.set("/work/z", Budget::of({{"weekly", 40}}));
        other.set("/work/a", Budget::of({{"weekly", 25}}));
        QVERIFY(!other.merge("/work/a", "/work/target").has_value());
        QVERIFY(!other.merge("/work/z", "/work/target").has_value());
        QCOMPARE(other.effective("/work/target").share("weekly"), 25.0);
    }

    void governingBudgetSurvivesChainsAndUnmerge() {
        Budgets budgets;
        budgets.set("/work/z", Budget::of({{"weekly", 40}}));
        budgets.set("/work/a", Budget::of({{"weekly", 25}}));
        budgets.set("/work/m", Budget::of({{"weekly", 5}}));
        QVERIFY(!budgets.merge("/work/z", "/work/target").has_value());
        // m (and a below it) joins the target later, as one chain.
        QVERIFY(!budgets.merge("/work/a", "/work/m").has_value());
        QVERIFY(!budgets.merge("/work/m", "/work/target").has_value());
        QCOMPARE(budgets.effective("/work/target").share("weekly"), 40.0);
        const QJsonObject before = budgetsJson(budgets);
        const Budget aOwn = budgets.get("/work/a");
        const Budget mOwn = budgets.get("/work/m");
        // Splitting the first one out hands the governing budget to the next
        // to have joined.
        budgets.unmerge("/work/z");
        QCOMPARE(budgets.effective("/work/target").share("weekly"), 25.0);
        QCOMPARE(budgets.get("/work/z").share("weekly"), 40.0);
        QVERIFY(!budgets.merge("/work/z", "/work/target").has_value());
        QCOMPARE(budgets.effective("/work/target").share("weekly"), 25.0);
        budgets.unmerge("/work/z");
        budgets.unmerge("/work/m");
        budgets.unmerge("/work/a");
        QVERIFY(budgets.merges().empty());
        QVERIFY(!budgetsJson(budgets).contains("mergeOrder"));
        QCOMPARE(budgets.get("/work/a").share("weekly"), aOwn.share("weekly"));
        QCOMPARE(budgets.get("/work/m").share("weekly"), mOwn.share("weekly"));
        QCOMPARE(budgets.get("/work/z").share("weekly"), 40.0);
        QCOMPARE(budgetsJson(budgets).value("projects"), before.value("projects"));
    }

    // Undo restores a snapshot onto an object that already holds the later
    // state (the window loads the file, then calls fromJson): nothing of the
    // later merge order may survive.
    void restoringASnapshotRestoresTheMergeOrder() {
        const QTemporaryDir dir;
        Budgets budgets;
        budgets.set("/work/z", Budget::of({{"weekly", 40}}));
        budgets.set("/work/a", Budget::of({{"weekly", 25}}));
        budgets.setName("/work/target", "shop");
        QVERIFY(!budgets.merge("/work/z", "/work/target").has_value());
        QVERIFY(!budgets.merge("/work/a", "/work/target").has_value());
        const QJsonObject saved = budgetsJson(budgets);
        budgets.unmerge("/work/z");
        QCOMPARE(budgets.effective("/work/target").share("weekly"), 25.0);
        budgets.setName("/work/other", "extra");
        readBudgetsJson(budgets, saved);
        QCOMPARE(budgets.mergedInto("/work/target"), (std::vector<std::string>{"/work/z", "/work/a"}));
        QCOMPARE(budgets.effective("/work/target").share("weekly"), 40.0);
        QCOMPARE(budgetsJson(budgets), saved);

        // The window's path: load the later file, then restore the snapshot.
        QVERIFY(saveBudgets(budgets, dir.filePath("budgets.json")));
        Budgets later;
        QVERIFY(loadBudgets(later, dir.filePath("budgets.json")));
        later.unmerge("/work/z");
        QVERIFY(!later.merge("/work/z", "/work/target").has_value());  // z now joined last: order a, z
        QCOMPARE(later.effective("/work/target").share("weekly"), 25.0);
        readBudgetsJson(later, saved);
        QCOMPARE(later.effective("/work/target").share("weekly"), 40.0);
        QCOMPARE(budgetsJson(later), saved);
    }

    void refusesSelfMergesAndCycles() {
        Budgets budgets;
        QCOMPARE(budgets.merge("/work/a", "/work/a"), std::optional<MergeRefusal>(MergeRefusal::Itself));
        QVERIFY(!budgets.merge("/work/a", "/work/b").has_value());
        QVERIFY(!budgets.merge("/work/b", "/work/c").has_value());
        QCOMPARE(budgets.merge("/work/c", "/work/a"), std::optional<MergeRefusal>(MergeRefusal::Loop));
        QCOMPARE(budgets.merge("/work/b", "/work/a"), std::optional<MergeRefusal>(MergeRefusal::Loop));
        QCOMPARE(budgets.merges().size(), 2);
        // A hand-edited loop is cut instead of hanging.
        readBudgetsJson(budgets, {{"merges", QJsonObject{{"/x", "/y"}, {"/y", "/x"}}}});
        QCOMPARE(budgets.merges().size(), 1);
        QVERIFY(!budgets.resolve("/x").empty());
    }

    // The core says what went wrong as a code; the edge words it.
    void aBudgetFailureIsWordedAtTheEdge() {
        FakeBudgetStore store;
        BudgetService service(store);
        QVERIFY(service.merge("/p/a", "/p/b").edit.ok());
        const BudgetEdit merged = service.rename("/p/a", "x");
        QVERIFY(merged.error.kind == BudgetError::Kind::MergedRename);
        QCOMPARE(budgetErrorText(merged.error), QString("/p/a is merged into /p/b; rename that project instead"));
        const MergeEdit itself = service.merge("/p/c", "/p/c");
        QVERIFY(budgetErrorText(itself.edit.error).contains("itself"));
        const MergeEdit loop = service.merge("/p/b", "/p/a");
        QVERIFY(budgetErrorText(loop.edit.error).contains("loop"));
    }

    void agyModelsFallIntoTheirQuotaGroups() {
        const auto family = [](const char *model) { return AgyModels::family(model); };
        QCOMPARE(family("gemini-4-neon-high"), QString("gemini-neon"));
        QCOMPARE(family("gemini-4-carbon-low"), QString("gemini-carbon"));
        QCOMPARE(family("gemini-pro-orchestrator-high"), QString("gemini-orchestrator"));
        QCOMPARE(family("claude-opus-5-5-medium"), QString("3p-opus"));
        QCOMPARE(family("claude-sonnet-5-5-xhigh"), QString("3p-sonnet"));
        QCOMPARE(family("gpt-5-4-high"), QString("3p-gpt"));
        QCOMPARE(family("Gemini-4-Neon-High"), QString("gemini-neon"));
        QCOMPARE(family("mystery-1"), QString("other-mystery-1"));
        QCOMPARE(AgyModels::group("gemini-neon"), std::string_view("gemini"));
        QCOMPARE(AgyModels::group("3p-opus"), std::string_view("3p"));
        QVERIFY(AgyModels::group("other-mystery-1").empty());
        // The windows count a family by the prefix their declaration gives.
        const ProviderInfo info = AgyProvider::describe();
        QVERIFY(info.window("agy.gemini.weekly")->counts("gemini-neon"));
        QVERIFY(!info.window("agy.gemini.weekly")->counts("3p-opus"));
        QVERIFY(info.window("agy.other.5h")->counts("3p-gpt"));
        QVERIFY(!info.window("agy.other.5h")->counts("other-mystery-1"));
        QCOMPARE(info.primary().id, std::string("agy.gemini.weekly"));
        for (const WindowSpec &w : info.windows)
            QVERIFY(w.reset == WindowSpec::Reset::OnUse);
    }

    void agyReadsFileUrisAsPaths() {
        QCOMPARE(AgyProjects::pathOf("file:///home/me/Work/app"), QString("/home/me/Work/app"));
        QCOMPARE(AgyProjects::pathOf("file:///home/me/Work/app/"), QString("/home/me/Work/app"));
        QCOMPARE(AgyProjects::pathOf("file:///home/me/My%20App"), QString("/home/me/My App"));
        QCOMPARE(AgyProjects::pathOf("/home/me/Work/app/"), QString("/home/me/Work/app"));
        QVERIFY(AgyProjects::pathOf("app").isEmpty());
        QVERIFY(AgyProjects::pathOf("").isEmpty());
        QCOMPARE(AgyProjects().canonical("file:///work/a/"), std::string("/work/a"));
        QCOMPARE(AgyProjects().canonical("/work/a"), std::string("/work/a"));
    }

    void agyParsesModelSteps() {
        std::string model;
        Message m;
        QVERIFY(AgyScanner::parseLine(AgyWorld::step(4, "gemini-4-neon-high", 2670, 138, 8201).toStdString(), "conv1",
                                      model, m));
        QCOMPARE(m.id, std::string("conv1:4"));
        QCOMPARE(m.tokens.input, 2670);
        QCOMPARE(m.tokens.output, 138);
        QCOMPARE(m.tokens.cacheRead, 8201);
        QCOMPARE(m.tokens.cacheWrite5m + m.tokens.cacheWrite1h, 0);
        QCOMPARE(m.family, std::optional<std::string>("gemini-neon"));
        QCOMPARE(m.model, std::optional<std::string>("gemini-4-neon-high"));
        QCOMPARE(m.session, std::optional<std::string>("conv1"));
        QCOMPARE(m.ts, QDateTime::fromString("2026-12-03T01:42:34Z", Qt::ISODate).toMSecsSinceEpoch());
        // A step that names no model takes the last one named.
        Message later;
        QVERIFY(AgyScanner::parseLine(R"({"step_index":5,"status":"DONE","created_at":"2026-12-03T01:43:00Z",)"
                                      R"("input_tokens":10,"output_tokens":1,"cache_read_tokens":0})",
                                      "conv1", model, later));
        QCOMPARE(later.family, std::optional<std::string>("gemini-neon"));
        // Steps without a model call, unfinished ones, and noise are skipped.
        Message none;
        QVERIFY(
            !AgyScanner::parseLine(R"({"step_index":1,"source":"USER_INPUT","type":"USER_INPUT"})", "c", model, none));
        QVERIFY(!AgyScanner::parseLine(R"({"step_index":2,"status":"RUNNING","model":"m","input_tokens":5})", "c",
                                       model, none));
        QVERIFY(!AgyScanner::parseLine(
            R"({"status":"DONE","model":"m","input_tokens":5,"created_at":"2026-12-03T01:43:00Z"})", "c", model, none));
        QVERIFY(!AgyScanner::parseLine("{\"input_tokens\": not json", "c", model, none));
        QVERIFY(!AgyScanner::parseLine(R"({"step_index":3,"model":"m","input_tokens":0,"output_tokens":0})", "c", model,
                                       none));
    }

    void agyScansIncrementallyAndCharges() {
        const AgyWorld world;
        world.summary("conv1", AgyWorld::uris({"file:///work/app/docs", "file:///work/app"}));
        write(world.transcript("conv1"), AgyWorld::step(0, "gemini-4-neon-high", 100, 10, 1000)
                                             + AgyWorld::step(1, "claude-opus-5-5-medium", 200, 20, 2000));
        AgyScanner scanner(toStd(world.brain()), AgySummaries::opener(world.summaries()));
        UsageCursor cursor;
        AgyHandedOver first;
        const ScanResult one = scanner.scanAll(cursor, first.sink());
        QCOMPARE(one.files, 1);
        QCOMPARE(one.messages, 2);
        const std::vector<Message> found = first.messages();
        QCOMPARE(found.size(), std::size_t(2));
        // The first listed workspace root is the project.
        QCOMPARE(found[0].project, std::string("/work/app/docs"));
        QCOMPARE(found[1].family, std::optional<std::string>("3p-opus"));
        QCOMPARE(cursor.projects.at("conv1"), std::string("/work/app/docs"));
        // An idle scan reads nothing.
        AgyHandedOver idle;
        QCOMPARE(scanner.scanAll(cursor, idle.sink()).files, 0);
        QVERIFY(idle.batches.empty());
        // An append reads only what was added.
        write(world.transcript("conv1"), AgyWorld::step(2, "gemini-4-neon-high", 5, 5, 5), true);
        AgyHandedOver more;
        QCOMPARE(scanner.scanAll(cursor, more.sink()).messages, 1);
        QCOMPARE(more.messages().front().id, std::string("conv1:2"));
        // A line still being written waits for its newline.
        const QByteArray whole = AgyWorld::step(3, "gemini-4-neon-high", 9, 9, 9);
        write(world.transcript("conv1"), whole.left(whole.size() - 6), true);
        AgyHandedOver partial;
        QCOMPARE(scanner.scanAll(cursor, partial.sink()).messages, 0);
        // scanUnit takes a path, as the hook gives it.
        write(world.transcript("conv1"), whole.right(6), true);
        AgyHandedOver unit;
        scanner.scanUnit(toStd(world.transcript("conv1")), cursor, unit.sink());
        QVERIFY(!unit.batches.empty());
    }

    // Whether a transcript is appended to or rewritten is unverified: a rewrite
    // is noticed three ways, and each reads the file again from the top.
    void agyNoticesARewrittenTranscript() {
        const AgyWorld world;
        world.summary("conv1", AgyWorld::uris({"file:///work/app"}));
        const QByteArray a = AgyWorld::step(0, "gemini-4-neon-high", 100, 10, 0);
        const QByteArray b = AgyWorld::step(1, "gemini-4-neon-high", 200, 20, 0);
        const QByteArray inserted = AgyWorld::step(9, "gemini-4-neon-high", 1, 1, 0);
        const auto scenario = [&](const QByteArray &before, const QByteArray &after) {
            write(world.transcript("conv1"), before);
            AgyScanner scanner(toStd(world.brain()), AgySummaries::opener(world.summaries()));
            UsageCursor cursor;
            AgyHandedOver first;
            static_cast<void>(scanner.scanAll(cursor, first.sink()));
            write(world.transcript("conv1"), after);
            AgyHandedOver again;
            static_cast<void>(scanner.scanAll(cursor, again.sink()));
            return static_cast<int>(again.messages().size());
        };
        // Shrunk.
        QCOMPARE(scenario(a + b, a), 1);
        // Longer, with a line inserted before the stored offset: the byte
        // before the offset is still a newline, but the last line moved.
        QCOMPARE(scenario(a + b, a + inserted + b + inserted), 4);
        // Replaced by something else that is longer and ends in a newline.
        QCOMPARE(scenario(a + b, b + a + b), 3);
        // Not rewritten: nothing again.
        QCOMPARE(scenario(a + b, a + b), 0);
        // The checksum is a stable 63-bit number of a line's bytes.
        QVERIFY(AgyScanner::checksum("abc") >= 0);
        QCOMPARE(AgyScanner::checksum("abc"), AgyScanner::checksum("abc"));
        QVERIFY(AgyScanner::checksum("abc") != AgyScanner::checksum("abd"));
    }

    void agyChargesASubagentToItsRoot() {
        const AgyWorld world;
        world.summary("root", AgyWorld::uris({"file:///work/app"}));
        world.summary("child", AgyWorld::uris({"file:///work/app/sub"}), "root");
        world.summary("grandchild", AgyWorld::uris({"file:///elsewhere"}), "child");
        // The chain is broken: the parent has no row, so the conversation's own workspace is used.
        world.summary("orphan", AgyWorld::uris({"file:///work/orphan"}), "missing");
        // A loop in the parents, which must not hang.
        world.summary("loop-a", AgyWorld::uris({"file:///work/loop"}), "loop-b");
        world.summary("loop-b", AgyWorld::uris({"file:///work/other"}), "loop-a");
        const AgySummaries summaries(world.summaries());
        QCOMPARE(summaries.projectOf("root").path, QString("/work/app"));
        QVERIFY(summaries.projectOf("root").settled);
        QCOMPARE(summaries.projectOf("child").path, QString("/work/app"));
        QCOMPARE(summaries.projectOf("grandchild").path, QString("/work/app"));
        QVERIFY(summaries.projectOf("grandchild").settled);
        // A broken chain answers with the conversation's own workspace, unsettled.
        QCOMPARE(summaries.projectOf("orphan").path, QString("/work/orphan"));
        QVERIFY(!summaries.projectOf("orphan").settled);
        QCOMPARE(summaries.projectOf("loop-a").path, QString("/work/loop"));
        QVERIFY(!summaries.projectOf("loop-a").settled);
        QVERIFY(summaries.projectOf("unknown").path.empty());
        // No database at all is "unknown", not a failure.
        QVERIFY(AgySummaries(world.dir.filePath("none.db")).projectOf("root").path.empty());
    }

    // A subagent whose parent has no summary yet stays on the stand-in, and is
    // charged to its root once the parent turns up; a transcript quiet for an
    // hour gives up on the parent and keeps its own workspace.
    void agyRetriesAMissingParentSummary() {
        const AgyWorld world;
        world.summary("child", AgyWorld::uris({"file:///work/app/sub"}), "root");
        write(world.transcript("child"), AgyWorld::step(0, "gemini-4-neon-high", 100, 10, 0));
        AgyScanner scanner(toStd(world.brain()), AgySummaries::opener(world.summaries()));
        UsageCursor cursor;
        AgyHandedOver first;
        static_cast<void>(scanner.scanAll(cursor, first.sink()));
        QCOMPARE(first.messages().front().project, std::string("agy:child"));
        QVERIFY(cursor.projects.empty());
        // Still missing: asked again, nothing linked.
        AgyHandedOver second;
        static_cast<void>(scanner.scanAll(cursor, second.sink()));
        QVERIFY(second.batches.empty());
        // The parent appears: the child is linked to the root's project, and the
        // shares held from the stand-in's usage are dropped with the move.
        world.summary("root", AgyWorld::uris({"file:///work/app"}));
        AgyHandedOver third;
        static_cast<void>(scanner.scanAll(cursor, third.sink()));
        QCOMPARE(third.batches.size(), std::size_t(1));
        QCOMPARE(third.batches.front().projects.front().path, std::string("/work/app"));
        QVERIFY(third.batches.front().reattributed);
        // An appended transcript resolves the same way, and says it moved earlier rows.
        world.summary("late", AgyWorld::uris({"file:///work/late"}), "later-root");
        write(world.transcript("late"), AgyWorld::step(0, "gemini-4-neon-high", 1, 1, 1));
        AgyHandedOver fourth;
        static_cast<void>(scanner.scanAll(cursor, fourth.sink()));
        world.summary("later-root", AgyWorld::uris({"file:///work/root2"}));
        write(world.transcript("late"), AgyWorld::step(1, "gemini-4-neon-high", 1, 1, 1), true);
        AgyHandedOver fifth;
        static_cast<void>(scanner.scanAll(cursor, fifth.sink()));
        QCOMPARE(fifth.messages().front().project, std::string("/work/root2"));
        QVERIFY(fifth.batches.front().reattributed);
        // Quiet for over an hour, the missing parent is given up on.
        world.summary("quiet", AgyWorld::uris({"file:///work/quiet"}), "never");
        write(world.transcript("quiet"), AgyWorld::step(0, "gemini-4-neon-high", 1, 1, 1));
        QFile quiet(world.transcript("quiet"));
        QVERIFY(quiet.open(QIODevice::ReadWrite));
        QVERIFY(
            quiet.setFileTime(QDateTime::currentDateTime().addSecs(-2LL * 3600), QFileDevice::FileModificationTime));
        quiet.close();
        AgyHandedOver sixth;
        static_cast<void>(scanner.scanAll(cursor, sixth.sink()));
        QCOMPARE(cursor.projects.at("quiet"), std::string("/work/quiet"));
    }

    // A line the writer finishes while a scan is storing is read whole.
    void agyReadsALineFinishedDuringTheScan() {
        const AgyWorld world;
        world.summary("conv1", AgyWorld::uris({"file:///work/app"}));
        const QByteArray whole = AgyWorld::step(1, "gemini-4-neon-high", 9, 9, 9);
        write(world.transcript("conv1"), AgyWorld::step(0, "gemini-4-neon-high", 1, 1, 1) + whole.left(20));
        AgyScanner scanner(toStd(world.brain()), AgySummaries::opener(world.summaries()));
        UsageCursor cursor;
        bool finished = false;
        std::vector<Message> stored;
        const ScanResult result = scanner.scanAll(cursor, [&](const ScanBatch &batch) {
            stored.insert(stored.end(), batch.messages.begin(), batch.messages.end());
            if (!finished) {
                finished = true;
                write(world.transcript("conv1"), whole.mid(20), true);
            }
            return static_cast<int>(batch.messages.size());
        });
        QVERIFY(!result.failed);
        QCOMPARE(stored.size(), std::size_t(2));
        QCOMPARE(stored.back().id, std::string("conv1:1"));
    }

    // The summaries row can lag the first steps: rows are charged to a stand-in
    // until a later scan finds the row, and the link it stores replaces it.
    void agyLinksAConversationOnceItsSummaryExists() {
        const AgyWorld world;
        write(world.transcript("conv1"), AgyWorld::step(0, "gemini-4-neon-high", 100, 10, 0));
        AgyScanner scanner(toStd(world.brain()), AgySummaries::opener(world.summaries()));
        UsageCursor cursor;
        AgyHandedOver first;
        static_cast<void>(scanner.scanAll(cursor, first.sink()));
        QCOMPARE(first.messages().front().project, std::string("agy:conv1"));
        QVERIFY(cursor.projects.empty());
        // The database appears; nothing new in the transcript, and the link is stored anyway.
        world.summary("conv1", AgyWorld::uris({"file:///work/app"}));
        AgyHandedOver second;
        static_cast<void>(scanner.scanAll(cursor, second.sink()));
        QCOMPARE(second.batches.size(), std::size_t(1));
        QCOMPARE(second.batches.front().projects.size(), std::size_t(1));
        QCOMPARE(second.batches.front().projects.front().path, std::string("/work/app"));
        QCOMPARE(second.batches.front().projects.front().provisional, std::string("agy:conv1"));
        QCOMPARE(cursor.projects.at("conv1"), std::string("/work/app"));
    }

    // One transcript the scanner can't make sense of never fails a scan.
    void agySkipsWhatItDoesNotUnderstand() {
        const AgyWorld world;
        world.summary("conv1", AgyWorld::uris({"file:///work/app"}));
        write(world.transcript("conv1"), "not json\n{\"a\":[1,2\n" + AgyWorld::step(1, "gemini-4-neon-high", 7, 7, 7));
        write(world.transcript("empty"), "");
        write(world.brain() + "/stray/notes.txt", "x");
        AgyScanner scanner(toStd(world.brain()), AgySummaries::opener(world.summaries()));
        UsageCursor cursor;
        AgyHandedOver found;
        const ScanResult result = scanner.scanAll(cursor, found.sink());
        QVERIFY(!result.failed);
        QCOMPARE(result.messages, 1);
    }

    // A conversation moved to another disk and linked back is still read.
    void agyFollowsALinkedConversation() {
        const AgyWorld world;
        const QTemporaryDir other;
        write(world.transcript("conv1"), AgyWorld::step(0, "gemini-4-neon-high", 100, 10, 0));
        QVERIFY(QDir().rename(world.brain() + "/conv1", other.filePath("conv1")));
        QVERIFY(QFile::link(other.filePath("conv1"), world.brain() + "/conv1"));
        AgyScanner scanner(toStd(world.brain()), AgySummaries::opener(world.summaries()));
        UsageCursor cursor;
        AgyHandedOver found;
        QCOMPARE(scanner.scanAll(cursor, found.sink()).messages, 1);
        QCOMPARE(found.messages().front().id, std::string("conv1:0"));
    }

    // A batch the store refuses is read again, and nothing is believed of it.
    void agyReadsARefusedBatchAgain() {
        const AgyWorld world;
        world.summary("conv1", AgyWorld::uris({"file:///work/app"}));
        write(world.transcript("conv1"), AgyWorld::step(0, "gemini-4-neon-high", 100, 10, 0));
        AgyScanner scanner(toStd(world.brain()), AgySummaries::opener(world.summaries()));
        UsageCursor cursor;
        const ScanResult refused = scanner.scanAll(cursor, [](const ScanBatch &) { return -1; });
        QVERIFY(refused.failed);
        QVERIFY(cursor.positions.empty());
        QVERIFY(cursor.projects.empty());
        AgyHandedOver again;
        QCOMPARE(scanner.scanAll(cursor, again.sink()).messages, 1);
    }

    // A resumed scan gives the lines it reads the model they would get in a single pass.
    void agyResumedScansKeepTheModelInherited() {
        const AgyWorld world;
        world.summary("conv1", AgyWorld::uris({"file:///work/app"}));
        const QByteArray nameless = "{\"step_index\":5,\"status\":\"DONE\",\"created_at\":\"2026-12-03T01:43:00Z\","
                                    "\"input_tokens\":10,\"output_tokens\":1,\"cache_read_tokens\":0}\n";
        write(world.transcript("conv1"), AgyWorld::step(0, "claude-opus-5-5-medium", 100, 10, 0));
        AgyScanner scanner(toStd(world.brain()), AgySummaries::opener(world.summaries()));
        UsageCursor cursor;
        AgyHandedOver first;
        static_cast<void>(scanner.scanAll(cursor, first.sink()));
        write(world.transcript("conv1"), nameless, true);
        AgyHandedOver second;
        static_cast<void>(scanner.scanAll(cursor, second.sink()));
        QCOMPARE(second.messages().size(), std::size_t(1));
        QCOMPARE(second.messages().front().family, std::optional<std::string>("3p-opus"));
        // The same as one pass over the whole file.
        UsageCursor fresh;
        AgyHandedOver whole;
        static_cast<void>(scanner.scanAll(fresh, whole.sink()));
        QCOMPARE(whole.messages().back().family, second.messages().front().family);
    }

    // A line is read whole up to a bound; a longer one is skipped, the lines
    // after it are not lost, and the cursor still verifies it on the next scan.
    void agySkipsAnOversizeLineAndStoresInBatches() {
        const AgyWorld world;
        world.summary("conv1", AgyWorld::uris({"file:///work/app"}));
        const QJsonObject pad{{"step_index", 99}, {"pad", QString(qsizetype{5} * 1024 * 1024, 'x')}};
        const QByteArray huge = QJsonDocument(pad).toJson(QJsonDocument::Compact) + "\n";
        QByteArray content = AgyWorld::step(0, "gemini-4-neon-high", 1, 1, 1) + huge;
        for (int i = 1; i <= 1200; ++i)
            content += AgyWorld::step(i, "gemini-4-neon-high", 1, 1, 1);
        content += huge;
        write(world.transcript("conv1"), content);
        AgyScanner scanner(toStd(world.brain()), AgySummaries::opener(world.summaries()));
        UsageCursor cursor;
        AgyHandedOver found;
        const ScanResult result = scanner.scanAll(cursor, found.sink());
        QVERIFY(!result.failed);
        QCOMPARE(result.messages, 1201);
        // At most 500 responses to a batch.
        std::size_t most = 0;
        for (const ScanBatch &batch : found.batches)
            most = std::max(most, batch.messages.size());
        QCOMPARE(most, std::size_t(500));
        // The oversize line ends the file: it is verified, not read again.
        AgyHandedOver again;
        QCOMPARE(scanner.scanAll(cursor, again.sink()).files, 0);
        QVERIFY(again.batches.empty());
    }

    void agyBoundsWhatOutsideDataSends() {
        QCOMPARE(AgyModels::family("---"), QString("other----"));
        QCOMPARE(AgyModels::family(""), QString("other-"));
        QJsonObject buckets;
        QVERIFY(!AgyPlan::parse(QByteArray(qsizetype{2} * 1024 * 1024, ' '), buckets));
        QJsonArray workspaces;
        for (int i = 0; i < 500; ++i)
            workspaces.append(QString("/work/%1").arg(i));
        const QJsonObject payload{{"cwd", "/work/app"}, {"workspacePaths", workspaces}};
        const SessionEvent event = AgySetup().sessionEvent(toStd(QString::fromUtf8(QJsonDocument(payload).toJson())));
        QCOMPARE(event.directories.front(), std::string("/work/app"));
        QVERIFY(event.directories.size() <= 40);
    }

    void agyReadsThePlanThroughItsCommand() {
        const AgyWorld world;
        EnvGuard env;
        const AgyUsage usage;
        const AgyStub stub(world.dir.path(), usage.answer());
        env.set("ALLOT_AGY_BIN", stub.path);
        const QString cache = world.dir.filePath("state/agy-usage.json");
        const AgyPlan plan(cache, world.brain());
        QVERIFY(plan.readings("main").empty());
        QCOMPARE(plan.changedAt(), std::int64_t(0));
        plan.refresh();
        QCOMPARE(stub.calls(), 1);
        const std::vector<Reading> readings = plan.readings("main");
        // The unknown bucket makes no reading; the unused group (no reset) reads
        // as nothing used and no window running, so the fleet still sees it.
        QCOMPARE(readings.size(), std::size_t(4));
        const auto find = [&](const char *window) {
            return *std::find_if(readings.cbegin(), readings.cend(),
                                 [window](const Reading &r) { return r.window == window; });
        };
        QVERIFY(std::abs(find("agy.gemini.weekly").percent - 10.0) < 1e-9);
        QVERIFY(std::abs(find("agy.gemini.5h").percent - 25.0) < 1e-9);
        QCOMPARE(find("agy.gemini.weekly").resetsAt, usage.weeklyResetMs());
        QCOMPARE(find("agy.gemini.weekly").source, std::string("agy-usage"));
        QCOMPARE(find("agy.gemini.weekly").account, std::string("main"));
        for (const char *idle : {"agy.other.weekly", "agy.other.5h"}) {
            QCOMPARE(find(idle).resetsAt, std::int64_t(0));
            QCOMPARE(find(idle).percent, 0.0);
            QVERIFY(find(idle).plausible());
        }
        QVERIFY(plan.changedAt() > 0);
        QCOMPARE(plan.scheduleResets().at("main"), find("agy.gemini.weekly").resetsAt);
        // Not due again yet: no second call.
        plan.refresh();
        QCOMPARE(stub.calls(), 1);
    }

    // A failed poll is "no reading", never 0% used: the cache keeps what it
    // had and the next attempt waits.
    void agyPlanFailuresAreNotReadings() {
        const AgyWorld world;
        EnvGuard env;
        const AgyUsage usage;
        const AgyStub stub(world.dir.path(), usage.answer());
        env.set("ALLOT_AGY_BIN", stub.path);
        const QString cache = world.dir.filePath("state/agy-usage.json");
        const AgyPlan plan(cache, world.brain());
        stub.fail(true);
        plan.refresh();
        QCOMPARE(stub.calls(), 1);
        QVERIFY(plan.readings("main").empty());
        QCOMPARE(plan.changedAt(), std::int64_t(0));
        // Backing off: asking again at once makes no call, even though the stub now works.
        stub.fail(false);
        plan.refresh();
        QCOMPARE(stub.calls(), 1);
        // Once the wait is over it works, and a later failure leaves the readings.
        QFile file(cache);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QJsonObject state = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        QCOMPARE(state.value("failures").toInt(), 1);
        state.insert("nextAttemptAt", 0);
        write(cache, QJsonDocument(state).toJson(QJsonDocument::Compact));
        plan.refresh();
        QCOMPARE(stub.calls(), 2);
        QCOMPARE(plan.readings("main").size(), std::size_t(4));
        ageAgyCache(cache);
        stub.fail(true);
        plan.refresh();
        QCOMPARE(stub.calls(), 3);
        QCOMPARE(plan.readings("main").size(), std::size_t(4));
        // Answers that are not a success are failures too.
        for (const char *answer : {"", "[]", R"({"status":"ERROR"})", R"({"status":"SUCCESS"})",
                                   R"({"status":"SUCCESS","command":{"data":{"groups":[]}}})", "garbage"}) {
            QJsonObject buckets;
            QVERIFY2(!AgyPlan::parse(answer, buckets), answer);
        }
    }

    void agyNeverPollsWithoutAgy() {
        const AgyWorld world;
        EnvGuard env;
        env.set("ALLOT_AGY_BIN", world.dir.filePath("no-agy"));
        const QString cache = world.dir.filePath("state/agy-usage.json");
        AgyPlan(cache, world.brain()).refresh();
        QVERIFY(!QFileInfo::exists(cache));
    }

    // A window that ends reads as the epoch again: a reading of no window
    // running, while the primary window's last reset stays known, and the
    // report tolerates it being past.
    void agyKeepsTheLastResetWhenAWindowEnds() {
        const AgyWorld world;
        EnvGuard env;
        const AgyUsage usage;
        const AgyStub stub(world.dir.path(), usage.answer());
        env.set("ALLOT_AGY_BIN", stub.path);
        const QString cache = world.dir.filePath("state/agy-usage.json");
        const AgyPlan plan(cache, world.brain());
        plan.refresh();
        const std::int64_t reset = plan.scheduleResets().at("main");
        write(stub.json, R"({"status":"SUCCESS","command":{"data":{"groups":[{"name":"g","buckets":[)"
                         R"({"id":"gemini-weekly","remaining_fraction":1,"reset_time":"1970-01-01T00:00:00Z"}]}]}}})");
        ageAgyCache(cache);
        plan.refresh();
        QCOMPARE(stub.calls(), 2);
        const std::vector<Reading> idle = plan.readings("main");
        QCOMPARE(idle.size(), std::size_t(1));
        QCOMPARE(idle.front().window, std::string("agy.gemini.weekly"));
        QCOMPARE(idle.front().resetsAt, std::int64_t(0));
        QCOMPARE(idle.front().percent, 0.0);
        QCOMPARE(plan.scheduleResets().at("main"), reset);
    }

    void agyReadsWhatItsHookSends() {
        const AgySetup setup;
        const SessionEvent event =
            setup.sessionEvent(R"({"conversationId":"c1","rootConversationId":"r1",)"
                               R"("workspacePaths":["/work/app/","file:///work/other"],)"
                               R"("cwd":"/work/app/docs","transcriptPath":"/t/transcript.jsonl",)"
                               R"("hookEventName":"PreInvocation","invocationNum":1})");
        QCOMPARE(event.session, std::string("r1"));
        QVERIFY(event.transcript.empty());  // not a file here, so not scanned
        QCOMPARE(event.directories, (std::vector<std::string>{"/work/app/docs", "/work/app", "/work/other"}));
        const AgyWorld world;
        write(world.transcript("c1"), AgyWorld::step(0, "gemini-4-neon-high", 1, 1, 1));
        const QString file = world.transcript("c1");
        QCOMPARE(setup.sessionEvent(toStd("{\"transcriptPath\":\"" + file + "\"}")).transcript, toStd(file));
        QVERIFY(event.readings.empty());
        QCOMPARE(setup.sessionEvent(R"({"conversationId":"c1"})").session, std::string("c1"));
        QVERIFY(setup.sessionEvent("garbage").session.empty());
        QVERIFY(!setup.status().connected());
    }

    void agyReadsWhichCallOpensATurn() {
        const auto call = [](const char *json) { return AgyHook::parse(QJsonDocument::fromJson(json).object()); };
        const AgyHook::Call first = call(R"({"conversationId":"c","lastUserInput":"hi","invocationNum":1})");
        QCOMPARE(first.invocation, std::int64_t{1});
        QCOMPARE(call(R"({"conversationId":"c","invocationNum":"4"})").invocation, std::int64_t{4});
        QCOMPARE(call(R"({"conversationId":"c","invocationNum":"x"})").invocation, std::int64_t{-1});
        QCOMPARE(call(R"({"conversationId":"c"})").invocation, std::int64_t{-1});
        QVERIFY(first.input != call(R"({"conversationId":"c","lastUserInput":"other"})").input);
        QVERIFY(call(R"({"conversationId":"c","rootConversationId":"r"})").subagent);
        QVERIFY(!call(R"({"conversationId":"c","rootConversationId":"c"})").subagent);

        using AgyHook::Phase;
        const auto phase = [&](const AgyHook::Call &c, const std::optional<AgyHook::Mark> &m = std::nullopt) {
            return AgyHook::phaseOf(c, m);
        };
        // No note: 0 or 1 opens a turn, a later number does not, none does.
        QVERIFY(phase(call(R"({"conversationId":"c","invocationNum":0})")) == Phase::First);
        QVERIFY(phase(first) == Phase::First);
        QVERIFY(phase(call(R"({"conversationId":"c","invocationNum":2})")) == Phase::Later);
        QVERIFY(phase(call(R"({"conversationId":"c"})")) == Phase::First);
        QVERIFY(phase(call(R"({})")) == Phase::Later);
        // A subagent never opens one.
        QVERIFY(phase(call(R"({"conversationId":"c","rootConversationId":"r","invocationNum":1})")) == Phase::Later);
        // With a note: another prompt, or a counter that did not rise, opens one.
        const AgyHook::Mark noted =
            AgyHook::markOf(call(R"({"conversationId":"c","lastUserInput":"hi","invocationNum":3})"), true);
        QVERIFY(phase(call(R"({"conversationId":"c","lastUserInput":"new","invocationNum":4})"), noted)
                == Phase::First);
        QVERIFY(phase(call(R"({"conversationId":"c","lastUserInput":"hi","invocationNum":3})"), noted) == Phase::First);
        QVERIFY(phase(call(R"({"conversationId":"c","lastUserInput":"hi","invocationNum":4})"), noted) == Phase::Later);
        QVERIFY(phase(call(R"({"conversationId":"c","lastUserInput":"hi"})"), noted) == Phase::Later);
    }

    void agyAnswersTheHookInItsOwnFormat() {
        using AgyHook::Phase;
        const HookVerdict over{"over its budget", ""};
        const HookVerdict near{"", "near its budget"};
        const HookVerdict none;
        const auto parsed = [](const AgyHook::Answer &a) {
            return QJsonDocument::fromJson(QByteArray::fromStdString(a.json)).object();
        };

        const QJsonObject stop = parsed(AgyHook::answer(Phase::First, false, over));
        QCOMPARE(stop.value("terminationBehavior").toString(), QString("terminate"));
        QCOMPARE(stop.value("injectSteps")
                     .toArray()
                     .at(0)
                     .toObject()
                     .value("errorMessage")
                     .toObject()
                     .value("userMessage")
                     .toString(),
                 QString("allot: over its budget"));
        const AgyHook::Answer advice = AgyHook::answer(Phase::First, false, near);
        QVERIFY(advice.warned);
        QVERIFY(!parsed(advice).contains("terminationBehavior"));
        QVERIFY(parsed(advice).value("injectSteps").toArray().at(0).toObject().contains("systemMessage"));
        QVERIFY(AgyHook::answer(Phase::First, false, none).json.empty());
        QVERIFY(!AgyHook::answer(Phase::First, false, none).warned);

        // In a turn already running: one warning, never a stop.
        const AgyHook::Answer warning = AgyHook::answer(Phase::Later, false, over);
        QVERIFY(warning.warned);
        QVERIFY(!parsed(warning).contains("terminationBehavior"));
        QVERIFY(AgyHook::answer(Phase::Later, true, over).json.empty());
        QVERIFY(AgyHook::answer(Phase::Later, true, over).warned);
        QVERIFY(AgyHook::answer(Phase::Later, false, none).json.empty());
        QVERIFY(!AgyHook::answer(Phase::Later, false, none).warned);
    }

    void agyKeepsANotePerConversation() {
        const QTemporaryDir dir;
        const AgyHook::Marks marks(dir.filePath("turns"));
        QVERIFY(!marks.find("c1"));
        QVERIFY(marks.save("c1", {"digest", 7, true}));
        const AgyHook::Mark got = marks.find("c1").value_or(AgyHook::Mark{"missing", 0, false});
        QCOMPARE(got.input, std::string("digest"));
        QCOMPARE(got.invocation, std::int64_t{7});
        QVERIFY(got.warned);
        QVERIFY(!marks.find("c2"));
        // A note nobody wrote is not one.
        write(dir.filePath("turns") + "/junk.json", "not json");
        QVERIFY(marks.save("c2", {"d", -1, false}));
        QVERIFY(marks.find("c2"));
    }

    void agySetsItselfUpWithoutTouchingOthers() {
        const QTemporaryDir dir;
        EnvGuard env;
        env.set("ALLOT_AGY_DIR", dir.filePath("gemini"));
        env.set("HOME", dir.filePath("home"));
        QDir().mkpath(dir.filePath("gemini/config"));
        write(dir.filePath("gemini/config/mcp_config.json"), R"({"mcpServers":{"docs":{"command":"d"}},"x":1})");
        AgySetup setup;
        QVERIFY(!setup.status().connected());
        const SetupResult first = setup.connect({"/usr/bin/allot", false});
        QVERIFY2(first.ok(), first.error.c_str());
        QCOMPARE(first.done.size(), std::size_t{3});
        QVERIFY(setup.status().connected());
        QVERIFY(setup.connect({"/usr/bin/allot", false}).done.empty());
        const QJsonObject config =
            QJsonDocument::fromJson(readFile(dir.filePath("gemini/config/mcp_config.json"))).object();
        QCOMPARE(config.value("x").toInt(), 1);
        QVERIFY(config.value("mcpServers").toObject().contains("docs"));
        QVERIFY(config.value("mcpServers").toObject().contains("allot"));
        QCOMPARE(setup.disconnect().done.size(), std::size_t{3});
        QVERIFY(!setup.status().connected());
        QVERIFY(setup.disconnect().done.empty());
        const QJsonObject kept =
            QJsonDocument::fromJson(readFile(dir.filePath("gemini/config/mcp_config.json"))).object();
        QCOMPARE(kept.value("mcpServers").toObject().keys(), QStringList{"docs"});
    }

    // agy migrates its config by creating mcp_config.json as an empty file. That
    // is an empty object, not an unreadable one: setup works, status sees it,
    // and remove leaves agy's file in place (as an empty object).
    void agyTreatsAnEmptyConfigFileAsAnEmptyObject_data() {
        QTest::addColumn<QByteArray>("content");
        QTest::newRow("zero bytes") << QByteArray();
        QTest::newRow("whitespace") << QByteArray(" \n\t\n");
    }

    void agyTreatsAnEmptyConfigFileAsAnEmptyObject() {
        QFETCH(QByteArray, content);  // NOLINT(misc-const-correctness): QFETCH declares it
        const QTemporaryDir dir;
        EnvGuard env;
        env.set("ALLOT_AGY_DIR", dir.filePath("gemini"));
        env.set("HOME", dir.filePath("home"));
        QDir().mkpath(dir.filePath("gemini/config"));
        const QString path = dir.filePath("gemini/config/mcp_config.json");
        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(content);
        }
        const AgyJson::Loaded loaded = AgyJson::load(path);
        QVERIFY(loaded.exists);
        QVERIFY(loaded.error.isEmpty());
        QVERIFY(loaded.object.isEmpty());
        AgySetup setup;
        const SetupResult first = setup.connect({"/usr/bin/allot", false});
        QVERIFY2(first.ok(), first.error.c_str());
        QVERIFY(setup.status().connected());
        QVERIFY(QJsonDocument::fromJson(readFile(path)).object().value("mcpServers").toObject().contains("allot"));
        QVERIFY(setup.disconnect().ok());
        QVERIFY(QFile::exists(path));
        const QJsonDocument after = QJsonDocument::fromJson(readFile(path));
        QVERIFY(after.isObject());
        QVERIFY(after.object().isEmpty());
    }

    // Not readable at all (here a folder where the file should be) is an error,
    // never an empty object.
    void agyRefusesAConfigPathItCannotRead() {
        const QTemporaryDir dir;
        const QString path = dir.filePath("mcp_config.json");
        QVERIFY(QDir().mkpath(path));
        const AgyJson::Loaded loaded = AgyJson::load(path);
        QVERIFY(loaded.exists);
        QVERIFY(!loaded.error.isEmpty());
    }

    // A read that fails after the file opened is not an empty file. On Linux
    // /proc/self/mem opens read-only, then readAll() fails with EIO and the
    // size is 0 (should the open itself fail here, the error path is the same).
    void configReadsThatFailAreUnreadableNotEmpty() {
        const QTemporaryDir dir;
        EnvGuard env;
        env.set("ALLOT_AGY_DIR", dir.filePath("gemini"));
        env.set("ALLOT_CLAUDE_DIR", dir.filePath("claude"));
        env.set("HOME", dir.filePath("home"));
        QDir().mkpath(dir.filePath("gemini/config"));
        QDir().mkpath(dir.filePath("claude"));
        const QString agyFile = dir.filePath("gemini/config/mcp_config.json");
        const QString claudeFile = dir.filePath("claude/settings.json");
        QVERIFY(QFile::link("/proc/self/mem", agyFile));
        QVERIFY(QFile::link("/proc/self/mem", claudeFile));
        QVERIFY(!AgyJson::load(agyFile).error.isEmpty());
        AgySetup agy;
        const SetupResult agyResult = agy.connect({"/usr/bin/allot", false});
        QVERIFY(!agyResult.ok());
        QVERIFY(QString::fromStdString(agyResult.error).contains("isn't readable JSON"));
        const SetupResult claudeResult = ClaudeSetup().disconnect();
        QVERIFY(!claudeResult.ok());
        QVERIFY(QString::fromStdString(claudeResult.error).contains("isn't readable JSON"));
        for (const QString &file : {agyFile, claudeFile}) {
            QCOMPARE(QFileInfo(file).symLinkTarget(), QStringLiteral("/proc/self/mem"));
            QVERIFY(!QFile::exists(file + ".allot-backup"));
        }
        QVERIFY(!QFile::exists(dir.filePath("gemini/config/hooks.json")));
    }

    void agyStillRefusesAMalformedConfigFile() {
        const QTemporaryDir dir;
        const QString path = dir.filePath("mcp_config.json");
        write(path, "{");
        QVERIFY(!AgyJson::load(path).error.isEmpty());
        write(path, "[1]");
        QVERIFY(!AgyJson::load(path).error.isEmpty());
    }

    // The fit never sees an official percentage fall in Claude's plans; agy
    // can bank a quota reset that drops a window back to 0%. The climb after
    // it is a new run, so steps still only rise and none spans the reset.
    void aBankedResetDoesNotBreakTheFit() {
        const std::int64_t reset = 1000 * Hour;
        const std::vector<Reading> readings{reading(10 * Hour, "agy.gemini.weekly", 5, reset, "agy-usage"),
                                            reading(11 * Hour, "agy.gemini.weekly", 10, reset, "agy-usage"),
                                            reading(12 * Hour, "agy.gemini.weekly", 15, reset, "agy-usage"),
                                            reading(13 * Hour, "agy.gemini.weekly", 0, reset, "agy-usage"),
                                            reading(14 * Hour, "agy.gemini.weekly", 3, reset, "agy-usage"),
                                            reading(15 * Hour, "agy.gemini.weekly", 20, reset, "agy-usage")};
        const auto steps = Calibration::steps(readings, 1.0, Week);
        double total = 0;
        for (const auto &step : steps) {
            QVERIFY(step.delta > 0);
            total += step.delta;
        }
        // The climb from the first reading (5 to 15) and the one from the reset (0 to 20) both count.
        QCOMPARE(total, 30.0);
    }

    // A provider can raise an allotment within a window: the plan's record falls
    // with the same reset. What climbs from there shows the new rate, even
    // while it stays below the level of before.
    void stepsFollowThePlanDownWithinAWindow() {
        const std::int64_t reset = 200 * Hour;
        const std::int64_t start = reset - Week;
        Reading stale = reading(start + (22 * Hour), "weekly", 24, reset, "statusline");
        stale.session = "idle";
        const std::vector<Reading> readings{
            reading(start + (10 * Hour), "weekly", 40, reset, "poll"),
            reading(start + (20 * Hour), "weekly", 52, reset, "poll"),
            reading(start + (21 * Hour), "weekly", 25, reset, "poll"),
            stale,
            reading(start + (23 * Hour), "weekly", 30, reset, "poll"),
            reading(start + (24 * Hour), "weekly", 36.5, reset, "poll"),
        };
        const auto steps = Calibration::steps(readings, 1.0, Week);
        QCOMPARE(steps.size(), 4);
        QCOMPARE(steps[1].to, start + (20 * Hour));
        QCOMPARE(steps[2].from, start + (21 * Hour));
        QCOMPARE(steps[2].to, start + (23 * Hour));
        QCOMPARE(steps[2].delta, 5.0);
        QCOMPARE(steps[3].from, start + (23 * Hour));
        QCOMPARE(steps[3].to, start + (24 * Hour));
        QCOMPARE(steps[3].delta, 6.5);
        // A fall within a stale reading's gap is not a new run: nothing is climbed twice.
        double total = 0;
        for (const auto &step : Calibration::steps({reading(start + (10 * Hour), "weekly", 30, reset, "poll"),
                                                    reading(start + (11 * Hour), "weekly", 40, reset, "poll"),
                                                    reading(start + (12 * Hour), "weekly", 37, reset, "poll"),
                                                    reading(start + (13 * Hour), "weekly", 41, reset, "poll")},
                                                   1.0, Week))
            total += step.delta;
        QCOMPARE(total, 41.0);
    }

    // The report follows the same fall at once: the level, the time it is as
    // of (so usage from before the fall isn't added again) and the shares.
    void aReportFollowsThePlanDownWithinAWindow() {
        PlanWeek w;
        FakeClock clock(w.start);
        const ReportService reports(w.provider, w.store, w.cache, w.names, clock);
        const Budgets budgets;
        const auto build = [&](std::int64_t at) {
            clock.set(at);
            return reports.build(budgets, {{}, true});
        };
        const auto given = [](const Report &r) {
            return r.find("/p/a")->usage("fake.week").percent + r.find("/p/b")->usage("fake.week").percent;
        };
        for (int k = 1; k <= 13; ++k)
            w.step(k, k % 2 == 0 ? "/p/a" : "/p/b", 1, 4);
        const std::int64_t peak = w.start + (26 * Hour);
        const Report before = build(peak + Minute);
        QVERIFY(before.window("fake.week")->fit.calibrated);
        QCOMPARE(before.window("fake.week")->current, 52.0);
        QVERIFY2(given(before) > 50, qPrintable(QString::number(given(before))));

        const std::int64_t fall = peak + Hour;
        w.read(fall, 25);
        const Report fallen = build(fall + Minute);
        QCOMPARE(fallen.window("fake.week")->current, 25.0);
        QCOMPARE(fallen.window("fake.week")->readingAt, fall);
        QVERIFY2(given(fallen) <= 25 + 1e-9, qPrintable(QString::number(given(fallen))));
        QVERIFY2(given(fallen) > 24, qPrintable(QString::number(given(fallen))));

        // The climb after it stays below the old level.
        const std::int64_t risen = fall + (2 * Hour);
        w.store.responses.append(PlanWeek::response(fall + Hour, "/p/a", 5));
        w.read(risen, 36.5);
        const WindowState week = *build(risen + Minute).window("fake.week");
        QCOMPARE(week.current, 36.5);
        QCOMPARE(week.readingAt, risen);

        // Idle sessions repeat older headers: none pulls the level down.
        for (const double stale : {34.0, 20.0}) {
            w.read(risen + Hour, stale);
            w.store.stored.last().session = "idle";
            w.store.stored.last().source = "statusline";
            const WindowState same = *build(risen + Hour + Minute).window("fake.week");
            QCOMPARE(same.current, 36.5);
            QCOMPARE(same.readingAt, risen);
        }
    }

    // The same when the run after the reset ends below the peak before it:
    // what was reached before the reset is not set aside for the longer run.
    void aBankedResetKeepsThePeakBeforeIt() {
        const std::int64_t reset = 200 * Hour;
        std::vector<Reading> readings;
        const std::vector<double> levels{5, 10, 15, 0, 3, 6, 9, 12};
        readings.reserve(levels.size());
        std::int64_t at = 40 * Hour;
        for (const double level : levels) {
            readings.push_back(reading(at, "agy.gemini.weekly", level, reset, "agy-usage"));
            at += Hour;
        }
        QCOMPARE(Calibration::credible(readings, Week).size(), readings.size());
        double total = 0;
        for (const auto &step : Calibration::steps(readings, 1.0, Week))
            total += step.delta;
        QVERIFY(total >= 15.0);
    }

    // A stale status line leaves the run it belongs to intact: [38 42 43 40 37 38 39]
    // from one session keeps the 40 that a greedy chain would lose.
    void aSessionsSlowRiseKeepsItsLowerReadings() {
        const std::int64_t reset = 1000 * Hour;
        std::vector<Reading> readings;
        const std::vector<double> levels{38, 42, 43, 40, 37, 38, 39};
        readings.reserve(levels.size());
        std::int64_t at = reset - Week + Hour;
        for (const double level : levels) {
            Reading r = reading(at, "weekly", level, reset, "statusline");
            r.session = "s";
            readings.push_back(r);
            at += Hour;
        }
        const auto kept = Calibration::credible(readings, Week);
        QVERIFY(std::any_of(kept.cbegin(), kept.cend(), [](const Reading &r) { return r.percent == 40; }));
        QCOMPARE(Calibration::credible(kept, Week).size(), kept.size());
    }

    // A chain is held to its own highest level, not just the reading before:
    // readings that slip a little at a time don't carry a high one along, so
    // the climb after them still shows in the steps.
    void readingsThatSlipAPointAtATimeDoNotHideTheClimbAfterThem() {
        const std::int64_t reset = 1000 * Hour;
        std::vector<Reading> readings;
        const std::vector<double> levels{12, 9, 6, 3, 4, 5, 6, 7, 8, 9};
        readings.reserve(levels.size());
        std::int64_t at = reset - Week + Hour;
        for (const double level : levels) {
            Reading r = reading(at, "weekly", level, reset, "statusline");
            r.session = "s";
            readings.push_back(r);
            at += Hour;
        }
        const auto kept = Calibration::credible(readings, Week);
        QVERIFY(std::none_of(kept.cbegin(), kept.cend(), [](const Reading &r) { return r.percent == 12; }));
        QVERIFY(Calibration::steps(readings, 1.0, Week).size() >= 4);  // up to the 6, then 7, 8 and 9
    }

    // Antigravity end to end on fixtures: the runtime offers it once it looks
    // installed, the daemon's steps read its transcript and poll its plan, and
    // the report names its four windows with the plan's readings.
    void agyIsAProviderOfTheRuntime() {
        const AgyWorld world;
        EnvGuard env;
        const AgyUsage usage;
        const AgyStub stub(world.dir.path(), usage.answer());
        env.set("ALLOT_AGY_DIR", world.root());
        env.set("ALLOT_AGY_BIN", stub.path);
        env.set("ALLOT_STATE_DIR", world.dir.filePath("state"));
        env.set("ALLOT_CONFIG_DIR", world.dir.filePath("config"));
        env.set("ALLOT_CLAUDE_DIR", world.dir.filePath("claude"));
        env.set("ALLOT_ACCOUNTS", world.dir.filePath("accounts.json"));
        env.set("ALLOT_OMARCHY_USAGE", world.dir.filePath("usage.json"));
        world.summary("conv1", AgyWorld::uris({"file:///work/app"}));
        const QDateTime now = QDateTime::currentDateTimeUtc();
        write(world.transcript("conv1"),
              AgyWorld::step(0, "gemini-4-neon-high", 1000, 100, 5000, now.addSecs(-120).toString(Qt::ISODate))
                  + AgyWorld::step(1, "claude-opus-5-5-medium", 500, 50, 0, now.addSecs(-60).toString(Qt::ISODate)));
        QCOMPARE(Runtime::providerIds(), (QStringList{"claude", "agy"}));
        QVERIFY(Runtime::knows("agy"));
        Runtime runtime("agy");
        QCOMPARE(runtime.info().id, std::string("agy"));
        QVERIFY2(runtime.open(), qPrintable(runtime.error()));
        runtime.sync().pollPlan();
        QCOMPARE(stub.calls(), 1);
        const ScanResult scanned = runtime.sync().refresh();
        QCOMPARE(scanned.messages, 2);
        const Report report = runtime.reports().build(Budgets{}, {});
        QCOMPARE(report.provider, std::string("agy"));
        QCOMPARE(report.windows.size(), std::size_t(4));
        QCOMPARE(report.primary().spec.id, std::string("agy.gemini.weekly"));
        QVERIFY(report.primary().known);
        QVERIFY(std::abs(report.primary().reading - 10.0) < 1e-9);
        // Counted under its key: no repository there, so the folder name.
        const ProjectUsage *app = report.find("app");
        QVERIFY(app != nullptr);
        QCOMPARE(app->total.output, 150);
        // The Gemini window counts the Gemini step only; the third-party window the other.
        QCOMPARE(app->usage("agy.gemini.weekly").tokens.output, 100);
        QCOMPARE(app->usage("agy.other.weekly").tokens.output, 50);
        // Claude Code is still there beside it, with its own rows.
        Runtime claude;
        QVERIFY2(claude.open(), qPrintable(claude.error()));
        QCOMPARE(claude.reports().build(Budgets{}, {}).provider, std::string("claude"));
        QVERIFY(claude.reports().build(Budgets{}, {}).projects.empty());
        QCOMPARE(runtime.weeks().build(Budgets{}, {}).provider, std::string("agy"));
    }

    // Claude is the one built-in provider and the default; a runtime built
    // around providers of its own can hold a second one and be addressed by id.
    void runtimeSelectsTheProviderItIsToldTo() {
        // agy is offered only once it looks installed, which this machine may or may not be.
        const QTemporaryDir none;
        EnvGuard env;
        env.set("ALLOT_AGY_DIR", none.filePath("gemini"));
        env.set("ALLOT_AGY_BIN", none.filePath("no-agy"));
        QCOMPARE(Runtime::providerIds(), QStringList{"claude"});
        QCOMPARE(Runtime::defaultProviderId(), QString("claude"));
        QVERIFY(Runtime::knows("claude"));
        QVERIFY(!Runtime::knows("fake"));
        QCOMPARE(Runtime().info().id, std::string("claude"));
        QCOMPARE(Runtime("nonesuch").info().id, std::string("claude"));

        Runtime::Providers held;
        held.push_back(std::make_unique<ClaudeProvider>());
        held.push_back(std::make_unique<FakeProvider>());
        const Runtime fake(std::move(held), "fake");
        QCOMPARE(fake.ids(), (QStringList{"claude", "fake"}));
        QCOMPARE(fake.info().id, std::string("fake"));
        QCOMPARE(fake.provider().info().name, std::string("Fake Agent"));

        Runtime::Providers again;
        again.push_back(std::make_unique<ClaudeProvider>());
        again.push_back(std::make_unique<FakeProvider>());
        Runtime byDefault(std::move(again), "");
        QCOMPARE(byDefault.info().id, std::string("claude"));
        QVERIFY(byDefault.provider("fake") != nullptr);
        QCOMPARE(byDefault.provider("fake")->info().id, std::string("fake"));
        QVERIFY(byDefault.provider("nonesuch") == nullptr);
    }

    // The services of a runtime work for the provider it selected, and the
    // report says whose it is.
    void runtimeServicesWorkForTheSelectedProvider() {
        const QTemporaryDir dir;
        qputenv("ALLOT_STATE_DIR", dir.filePath("state").toUtf8());
        qputenv("ALLOT_CONFIG_DIR", dir.filePath("config").toUtf8());
        qputenv("ALLOT_CLAUDE_DIR", dir.filePath("claude").toUtf8());
        qputenv("ALLOT_ACCOUNTS", dir.filePath("accounts.json").toUtf8());
        qputenv("ALLOT_OMARCHY_USAGE", dir.filePath("usage.json").toUtf8());
        for (const QString &id : {QString("claude"), QString("fake")}) {
            Runtime::Providers held;
            held.push_back(std::make_unique<ClaudeProvider>());
            held.push_back(std::make_unique<FakeProvider>());
            Runtime runtime(std::move(held), id);
            QVERIFY2(runtime.open(), qPrintable(runtime.error()));
            const Report report = runtime.reports().build(Budgets{}, {});
            QCOMPARE(report.provider, toStd(id));
            QCOMPARE(reportJson(report).value("provider").toString(), id);
            QCOMPARE(report.windows.front().spec.id, runtime.info().windows.front().id);
            QCOMPARE(report.windows.size(), runtime.info().windows.size());
            QCOMPARE(runtime.weeks().build(Budgets{}, {}).provider, toStd(id));
        }
        qunsetenv("ALLOT_STATE_DIR");
        qunsetenv("ALLOT_CONFIG_DIR");
        qunsetenv("ALLOT_CLAUDE_DIR");
        qunsetenv("ALLOT_ACCOUNTS");
        qunsetenv("ALLOT_OMARCHY_USAGE");
    }

    void mcpServesToolsAndTheSkill() {
        McpServer server("/work/a");
        const QJsonObject init = server.handle({{"jsonrpc", "2.0"},
                                                {"id", 1},
                                                {"method", "initialize"},
                                                {"params", QJsonObject{{"protocolVersion", "2025-06-18"}}}});
        QCOMPARE(init["result"].toObject().value("protocolVersion").toString(), QString("2025-06-18"));
        QVERIFY(init["result"]
                    .toObject()
                    .value("capabilities")
                    .toObject()
                    .value("extensions")
                    .toObject()
                    .contains("io.modelcontextprotocol/skills"));
        QVERIFY(server.handle({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}).isEmpty());

        const QJsonObject tools = server.handle({{"jsonrpc", "2.0"}, {"id", 2}, {"method", "tools/list"}});
        QCOMPARE(tools["result"].toObject().value("tools").toArray().size(), 2);

        const QJsonObject skills = server.handle({{"jsonrpc", "2.0"}, {"id", 3}, {"method", "skills/list"}});
        const QJsonObject skill = skills["result"].toObject().value("skills").toArray().first().toObject();
        QCOMPARE(skill["uri"].toString(), QString("skill://budget/SKILL.md"));
        QCOMPARE(skill["frontmatter"].toObject().value("name").toString(), QString("budget"));

        const QJsonObject read = server.handle({{"jsonrpc", "2.0"},
                                                {"id", 4},
                                                {"method", "resources/read"},
                                                {"params", QJsonObject{{"uri", "skill://budget/SKILL.md"}}}});
        const QString text =
            read["result"].toObject().value("contents").toArray().first().toObject().value("text").toString();
        QVERIFY(text.startsWith("---\nname: budget\n"));
        // The listed digest is the served file's.
        const QString digest = "sha256:" + QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex();
        QCOMPARE(skill["resources"].toArray().first().toObject().value("digest").toString(), digest);

        // A 2026-07-28 request gets the stateless result envelope.
        const QJsonObject meta{{"io.modelcontextprotocol/protocolVersion", "2026-07-28"}};
        const QJsonObject stateless =
            server
                .handle(
                    {{"jsonrpc", "2.0"}, {"id", 7}, {"method", "tools/list"}, {"params", QJsonObject{{"_meta", meta}}}})
                .value("result")
                .toObject();
        QCOMPARE(stateless["resultType"].toString(), QString("complete"));
        QCOMPARE(stateless["_meta"]
                     .toObject()
                     .value("io.modelcontextprotocol/serverInfo")
                     .toObject()
                     .value("name")
                     .toString(),
                 QString("allot"));
        QCOMPARE(server
                     .handle({{"jsonrpc", "2.0"},
                              {"id", 8},
                              {"method", "skills/list"},
                              {"params", QJsonObject{{"_meta", meta}}}})
                     .value("result")
                     .toObject()
                     .value("cacheScope")
                     .toString(),
                 QString("public"));
        QVERIFY(!server.handle({{"jsonrpc", "2.0"}, {"id", 9}, {"method", "tools/list"}})
                     .value("result")
                     .toObject()
                     .contains("resultType"));

        const QJsonObject unknown = server.handle({{"jsonrpc", "2.0"}, {"id", 5}, {"method", "nope"}});
        QCOMPARE(unknown["error"].toObject().value("code").toInt(), -32601);
    }

    void themeFallsBack() {
        const QTemporaryDir dir;
        const Theme theme(dir.path());
        QCOMPARE(theme.accent(), QString("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QString("black"));
        QVERIFY(theme.dark());
    }

    void themeReadsThePalette() {
        const QTemporaryDir dir;
        write(dir.path() + "/theme/colors.toml",
              "mode = \"light\"\naccent = \"#112233\"\nbackground = \"#fafafa\"\nred = \"#aa0000\"\n");
        const Theme theme(dir.path());
        QCOMPARE(theme.accent(), QString("#112233"));
        QCOMPARE(theme.accentForeground(), QString("white"));
        QCOMPARE(theme.background(), QString("#fafafa"));
        QCOMPARE(theme.danger(), QString("#aa0000"));
        QVERIFY(!theme.dark());
    }

    void themeFollowsHyprlandRoundingAndFont() {
        const QTemporaryDir dir;
        const QString response = dir.filePath("response.json");
        const QString command = dir.filePath("hyprctl");
        const QString font = dir.filePath("font");
        write(command, "#!/bin/sh\ncat '" + response.toUtf8() + "'\n");
        write(font, "#!/bin/sh\necho 'Test Mono'\n");
        for (const auto &f : {command, font})
            QVERIFY(QFile::setPermissions(f, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        write(response, "{\"int\":0}");
        // Not const: the hyprctl and font processes finish later and set its radius and font.
        Theme theme(dir.path(), nullptr, command, font);  // NOLINT(misc-const-correctness)
        QCOMPARE(theme.radius(), 0);
        write(response, "{\"int\":6}");
        QTRY_COMPARE(theme.radius(), 6);
        QTRY_COMPARE(theme.fontFamily(), QString("Test Mono"));
    }

    void translatorFallsBackToEnglish() {
        const QTemporaryDir dir;
        const Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        const QTemporaryDir dir;
        write(dir.path() + "/language", "pt-BR\n");
        write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})");
        write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})");
        const Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
    }

    void shippedCatalogsAreValid() {
        const auto nameList = QDir(":/i18n").entryList();
        for (const auto &name : nameList) {
            QFile file(":/i18n/" + name);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QJsonParseError error;
            QJsonDocument::fromJson(file.readAll(), &error);
            QVERIFY2(error.error == QJsonParseError::NoError, qPrintable(name));
        }
    }

    // The services against the fakes in fakes.h: no files, database or clock.
    void budgetServiceStoresOnlyRealChanges() {
        FakeBudgetStore store;
        BudgetService service(store);
        Budget budget;
        budget.setShare("weekly", 20);
        QVERIFY(service.setBudget("/p/a", budget).changed);
        QCOMPARE(store.saves, 1);
        const BudgetEdit again = service.setBudget("/p/a", budget);
        QVERIFY(again.ok());
        QVERIFY(!again.changed);
        QCOMPARE(store.saves, 1);
        QVERIFY(service.clearBudget("/p/a").changed);
        QCOMPARE(store.saves, 2);
    }

    // A store that can't save or read shares is reported on stderr once, and
    // the report still comes out.
    void failedShareSavesAndReadsAreReportedOnceAndTheReportGoesOn() {
        FakeUsageStore store;
        FakeFitCache cache;
        cache.failShares = true;
        const FakeProvider provider;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const std::int64_t now = 1'000'000'000'000;
        const FakeClock clock(now);
        Message m;
        m.ts = now - Hour;
        m.project = "/p/a";
        m.session = "s1";
        m.family = "any";
        m.tokens.output = 1000;
        store.responses = {m};
        Reading week;
        week.ts = now - Hour;
        week.window = "fake.week";
        week.percent = 30;
        week.resetsAt = now + (24 * Hour);
        week.source = "poll";
        week.provider = "fake";
        store.stored = {week};
        const ReportService reports(provider, store, cache, names, clock);

        QTemporaryFile captured;
        QVERIFY(captured.open());
        static_cast<void>(fflush(stderr));
        const int saved = dup(fileno(stderr));
        QVERIFY(saved >= 0);
        QVERIFY(dup2(captured.handle(), fileno(stderr)) >= 0);
        const Report first = reports.build(Budgets());
        const Report second = reports.build(Budgets());
        static_cast<void>(fflush(stderr));
        if (saved >= 0)
            static_cast<void>(dup2(saved, fileno(stderr)));
        close(saved);

        QVERIFY(first.find("/p/a"));
        QVERIFY(second.find("/p/a"));
        captured.seek(0);
        const QString text = QString::fromUtf8(captured.readAll());
        QCOMPARE(text.count("the held shares"), 1);
    }

    void budgetServiceReportsStoreFailures() {
        FakeBudgetStore store;
        store.failure = "disk full";
        BudgetService service(store);
        Budget budget;
        budget.setShare("weekly", 10);
        const BudgetEdit edit = service.setBudget("/p/a", budget);
        QVERIFY(!edit.ok());
        QVERIFY(edit.error.kind == BudgetError::Kind::Storage);
        QCOMPARE(edit.error.text, std::string("disk full"));
    }

    void budgetServiceRefusesBudgetsOnMergedProjects() {
        FakeBudgetStore store;
        BudgetService service(store);
        QVERIFY(service.merge("/p/a", "/p/b").edit.ok());
        Budget budget;
        budget.setShare("weekly", 5);
        QVERIFY(!service.setBudget("/p/a", budget).ok());
        QVERIFY(service.unmerge("/p/a").ok());
        QVERIFY(service.setBudget("/p/a", budget).ok());
    }

    void budgetServiceRestoresASnapshot() {
        FakeBudgetStore store;
        BudgetService service(store);
        Budget budget;
        budget.setShare("weekly", 30);
        const BudgetEdit edit = service.setBudget("/p/a", budget);
        QVERIFY(service.restore(edit.before).ok());
        Budgets loaded;
        QVERIFY(service.load(loaded).ok());
        QVERIFY(!loaded.get("/p/a").isSet());
    }

    void readingServiceSkipsUnchangedReadings() {
        FakeUsageStore store;
        ReadingService service(store, "claude");
        Reading r;
        r.ts = 1'000'000;
        r.window = "weekly";
        r.percent = 12;
        r.source = "statusline";
        r.account = "main";
        QCOMPARE(service.record({r}), 1);
        r.ts += 1000;
        QCOMPARE(service.record({r}), 0);
        r.percent = 13;
        r.ts += 1000;
        QCOMPARE(service.record({r}), 1);
        QCOMPARE(store.stored.size(), 2);
    }

    void syncServiceImportsOnlyWhenTheSourceChanged() {
        FakeUsageStore store;
        FakeScanLedger ledger;
        ReadingService readings(store, "fake");
        FakeProvider provider;
        Reading r;
        r.ts = 5000;
        r.window = "fake.week";
        r.percent = 40;
        r.source = "poll";
        r.account = "main";
        provider.planSource.held = {r};
        provider.planSource.changed = 100;
        SyncService sync(provider, ledger, readings);
        std::int64_t seen = 0;
        QCOMPARE(sync.importReadingsChangedSince(seen), 1);
        QCOMPARE(seen, std::int64_t(100));
        QCOMPARE(sync.importReadingsChangedSince(seen), 0);
        QVERIFY(!provider.planSource.askedFor.isEmpty());
        sync.refresh();
        QCOMPARE(provider.source.scans, 1);
        sync.scanUnit("/t/x.jsonl");
        QCOMPARE(provider.source.units, QStringList{"/t/x.jsonl"});
    }

    // What one transcript's scan stores is keyed at once, so a hook in a
    // folder inside its project finds it under the project's key.
    void aScannedTranscriptIsKeyedAtOnce() {
        const QTemporaryDir dir;
        SqliteStore store(dir.filePath("allot.db"));
        FakeProvider provider;
        ReadingService readings(store, provider.info().id);
        const FakeWorkspaces workspaces;
        ProjectKeys keys(workspaces, store);
        SyncService sync(provider, store, readings, &keys);
        ScanBatch batch;
        batch.path = "/t/s1.jsonl";
        batch.messages = {Message{"msg_1", 10, "/w/repo", std::string("s1"), {}, {}, {}}};
        provider.source.pending = {batch};
        sync.scanUnit("/t/s1.jsonl");
        QCOMPARE(store.projectKeys().at("/w/repo"), std::string("repo"));
        QCOMPARE(keys.of("/w/repo/sub"), std::string("repo"));
    }

    // A scan finds transcripts in whatever order the disk lists them: a folder
    // found before the project it is in is still keyed as that project.
    void aScanKeysTheSameWhateverItsOrder() {
        const QTemporaryDir dir;
        SqliteStore store(dir.filePath("allot.db"));
        FakeProvider provider;
        ReadingService readings(store, provider.info().id);
        const FakeWorkspaces workspaces;
        ProjectKeys keys(workspaces, store);
        SyncService sync(provider, store, readings, &keys);
        ScanBatch inside;
        inside.path = "/t/s1.jsonl";
        inside.messages = {Message{"msg_1", 10, "/w/diary/drafts", std::string("s1"), {}, {}, {}}};
        ScanBatch parent;
        parent.path = "/t/s2.jsonl";
        parent.messages = {Message{"msg_2", 20, "/w/diary", std::string("s2"), {}, {}, {}}};
        provider.source.pending = {inside, parent};
        sync.scan();
        QCOMPARE(store.projectKeys().at("/w/diary"), std::string("diary"));
        QCOMPARE(store.projectKeys().at("/w/diary/drafts"), std::string("diary"));
    }

    // The source is handed the ledger's cursor, and what it finds goes back to the ledger.
    void syncServiceKeepsTheLedgerAsTheCursor() {
        FakeUsageStore store;
        FakeScanLedger ledger;
        ledger.read["/t/a"] = 30;
        ledger.folders["-a"] = "/p/a";
        ReadingService readings(store, "fake");
        FakeProvider provider;
        ScanBatch batch;
        batch.path = "/t/a";
        batch.offset = 80;
        batch.messages.push_back(Message{});
        provider.source.pending = {batch};
        SyncService sync(provider, ledger, readings);
        QCOMPARE(sync.scan().messages, 1);
        QCOMPARE(provider.source.seen.positions.at("/t/a"), std::int64_t(30));
        QCOMPARE(provider.source.seen.projects.at("-a"), std::string("/p/a"));
        QCOMPARE(ledger.read.at("/t/a"), std::int64_t(80));
        QCOMPARE(sync.scan().messages, 0);
        QCOMPARE(provider.source.seen.positions.at("/t/a"), std::int64_t(80));
    }

    void sessionServiceLetsPromptsThroughWhenBudgetsCannotBeRead() {
        FakeUsageStore store;
        FakeScanLedger ledger;
        FakeFitCache cache;
        FakeProvider provider;
        const FakeWorkspaces workspaces;
        FakeBudgetStore budgetStore;
        const FakeClock clock(10'000);
        const ProjectNames names(workspaces);
        const ReportService reports(provider, store, cache, names, clock);
        ReadingService readings(store, "fake");
        SyncService sync(provider, ledger, readings);
        BudgetService budgets(budgetStore);
        SessionService sessions(provider, {sync, readings, reports, budgets}, store, clock);
        SessionEvent event;
        event.session = "s1";
        event.transcript = "/t/s1.jsonl";
        event.directories = {"/p/a"};

        budgetStore.failure = "unreadable";
        QVERIFY(!sessions.promptSubmitted(event).has_value());

        budgetStore.failure.clear();
        const std::optional<SessionView> view = sessions.promptSubmitted(event);
        QVERIFY(view.has_value());
        QVERIFY(view && !view->project.has_value());
        QCOMPARE(provider.source.units, QStringList({"/t/s1.jsonl", "/t/s1.jsonl"}));
        QCOMPARE(store.sessions.size(), 1);
        QCOMPARE(store.sessions.first().account, QString("main"));
    }

    // A status line whose numbers name a window that has not begun yet, or
    // began a week after the moment the reading is dated, describes some other
    // account's plan (a session resumed under another account showed one
    // plan's level under the other's schedule). It is never recorded; the
    // session's real reading is.
    void aStatusLineNamingAWindowThatHasNotBegunIsNotRecorded() {
        FakeUsageStore store;
        FakeScanLedger ledger;
        FakeFitCache cache;
        FakeProvider provider;
        const FakeWorkspaces workspaces;
        FakeBudgetStore budgetStore;
        const std::int64_t now = 20 * Week;
        const FakeClock clock(now);
        const ProjectNames names(workspaces);
        const ReportService reports(provider, store, cache, names, clock);
        ReadingService readings(store, "fake");
        SyncService sync(provider, ledger, readings);
        BudgetService budgets(budgetStore);
        SessionService sessions(provider, {sync, readings, reports, budgets}, store, clock);
        SessionEvent event;
        event.session = "s1";
        const auto header = [&](double percent, std::int64_t resetsAt) {
            Reading r;
            r.window = "fake.week";
            r.percent = percent;
            r.resetsAt = resetsAt;
            r.source = "statusline";
            return r;
        };
        event.readings = {header(17, now + Week + (12 * Hour))};  // a window that starts in 12 hours
        sessions.statusLine(event);
        QCOMPARE(store.stored.size(), 0);
        event.readings = {header(9, now + (72 * Hour))};
        sessions.statusLine(event);
        QCOMPARE(store.stored.size(), 1);
        QCOMPARE(store.stored.first().percent, 9.0);
        // A session that last spoke before its window began, and shows the
        // current window's numbers now, is read as of now.
        Message spoke;
        spoke.ts = now - (2 * Week);
        spoke.session = "s2";
        spoke.family = "any";
        store.responses.append(spoke);
        event.session = "s2";
        event.readings = {header(4, now + (12 * Hour))};
        event.readings[0].window = "fake.day";
        sessions.statusLine(event);
        QCOMPARE(store.stored.size(), 2);
        QCOMPARE(store.stored.last().ts, now);
    }

    void aStatusLineThatChangedSinceTheSessionLastSpokeIsDatedNow() {
        const std::int64_t now = 20 * Week;
        const std::int64_t spoke = now - (20 * Hour);
        StatusLineRig rig(now);
        // The session spoke, and its headers then showed 35.
        rig.speaksAt(spoke);
        rig.store.stored.append(rig.plan(spoke, 35));
        // It wakes with the plan at 62: that is of now, not of the day before.
        rig.shows(62);
        QCOMPARE(rig.store.stored.size(), 2);
        QCOMPARE(rig.store.stored.last().percent, 62.0);
        QCOMPARE(rig.store.stored.last().ts, now);
    }

    // The session's own earlier reading can be of a response before the last
    // one, because the status line runs before the newest is scanned: the
    // last response then has no reading at its time at all.
    void aStatusLineAboveTheSessionsEarlierReadingIsDatedNowEvenWithNoneAtItsLastResponse() {
        const std::int64_t now = 20 * Week;
        const std::int64_t spoke = now - (5 * Hour);
        StatusLineRig rig(now);
        rig.speaksAt(spoke);
        rig.store.stored.append(rig.plan(spoke - Hour, 17));
        rig.shows(36);
        QCOMPARE(rig.store.stored.size(), 2);
        QCOMPARE(rig.store.stored.last().ts, now);
    }

    // With nothing of the session's own to compare, the plan's own readings
    // soon after its last response say whether the numbers were already true.
    void aFirstStatusLineAboveThePlansReadingsAfterTheSessionSpokeIsDatedNow() {
        const std::int64_t now = 20 * Week;
        const std::int64_t spoke = now - (5 * Hour);
        StatusLineRig rig(now);
        rig.speaksAt(spoke);
        rig.store.stored.append(rig.plan(spoke + (10 * Minute), 17, "omarchy", ""));
        rig.shows(36);
        QCOMPARE(rig.store.stored.size(), 2);
        QCOMPARE(rig.store.stored.last().ts, now);
        // Numbers the plan agrees with keep the session's last response as their time.
        StatusLineRig agreeing(now);
        agreeing.speaksAt(spoke);
        agreeing.store.stored.append(agreeing.plan(spoke + (10 * Minute), 36, "omarchy", ""));
        agreeing.shows(36);
        QCOMPARE(agreeing.store.stored.size(), 2);
        QCOMPARE(agreeing.store.stored.last().ts, spoke);
    }

    // An idle session keeps showing what its last response showed; however
    // often it is asked, that adds nothing.
    void anIdleSessionRepeatingItsValueAddsNoReadings() {
        const std::int64_t now = 20 * Week;
        const std::int64_t spoke = now - (20 * Hour);
        StatusLineRig rig(now);
        rig.speaksAt(spoke);
        rig.store.stored.append(rig.plan(spoke, 35));
        rig.shows(35);
        rig.clock.set(now + Hour);
        rig.shows(35);
        QCOMPARE(rig.store.stored.size(), 1);
        // Once it has moved, repeating the new value adds nothing either.
        rig.shows(62);
        QCOMPARE(rig.store.stored.size(), 2);
        rig.clock.set(now + (2 * Hour));
        rig.shows(62);
        rig.shows(62);
        QCOMPARE(rig.store.stored.size(), 2);
        // The same holds when the plan's record, just after that response, was
        // lower: that is what dated the first number now, and it does not
        // date the repeat now again once the session has been read.
        StatusLineRig behind(now);
        behind.speaksAt(spoke);
        behind.store.stored.append(behind.plan(spoke + (10 * Minute), 17, "omarchy", ""));
        behind.shows(36);
        QCOMPARE(behind.store.stored.size(), 2);
        behind.clock.set(now + (6 * Minute));
        behind.shows(36);
        QCOMPARE(behind.store.stored.size(), 2);
        QCOMPARE(behind.store.stored.last().ts, now);
        // A session that has never been read keeps its last response's time.
        StatusLineRig fresh(now);
        fresh.speaksAt(spoke);
        fresh.shows(35);
        fresh.shows(35);
        QCOMPARE(fresh.store.stored.size(), 1);
        QCOMPARE(fresh.store.stored.first().ts, spoke);
    }

    void projectNamesPrefixCheckoutsInAWorkspace() {
        FakeWorkspaces workspaces;
        workspaces.workspaces.insert("/w/app");
        const ProjectNames names(workspaces);
        QCOMPARE(names.displayName("/w/app/master"), QString("app/master"));
        QCOMPARE(names.displayName("/w/other/master"), QString("master"));
    }

    void notificationServiceStaysQuietWithNothingBudgeted() {
        const FakeUsageStore store;
        FakeFitCache cache;
        const FakeProvider provider;
        const FakeWorkspaces workspaces;
        FakeNotificationLog log;
        FakeNotifier notifier;
        const FakeClock clock(10'000);
        const ProjectNames names(workspaces);
        const ReportService reports(provider, store, cache, names, clock);
        NotificationService service(provider, reports, log, notifier);
        QCOMPARE(service.notifyBudgets(Budgets()), 0);
        QCOMPARE(service.notifyBudgets(Budgets()), 0);
        QVERIFY(notifier.sent.isEmpty());
    }

    void failedUndoAndRedoLeaveTheHistoryAlone() {
        FakeBudgetStore store;
        BudgetService service(store);
        BudgetHistory history(service);
        const BudgetEdit edit = service.setBudget("/p/a", Budget::of({{"weekly", 25}}));
        history.record(edit.before);
        QVERIFY(history.canUndo());

        store.failure = "unreadable";
        QVERIFY(!history.undo().ok());
        QVERIFY(history.canUndo());
        QVERIFY(!history.canRedo());

        store.failure.clear();
        QVERIFY(history.undo().ok());
        QVERIFY(!history.canUndo());
        QVERIFY(history.canRedo());

        store.failure = "unreadable";
        QVERIFY(!history.redo().ok());
        QVERIFY(history.canRedo());
        QVERIFY(!history.canUndo());

        // A later redo puts the budget back; it never applies an empty snapshot.
        store.failure.clear();
        QVERIFY(history.redo().ok());
        Budgets loaded;
        QVERIFY(service.load(loaded).ok());
        QCOMPARE(loaded.get("/p/a").share("weekly"), 25.0);
    }

    void historyFlagsFollowEditsUndoAndRedo() {
        FakeBudgetStore store;
        BudgetService service(store);
        BudgetHistory history(service);
        QVERIFY(!history.canUndo());
        QVERIFY(!history.canRedo());
        history.record(service.setBudget("/p/a", Budget::of({{"weekly", 10}})).before);
        QVERIFY(history.canUndo());
        QVERIFY(!history.canRedo());
        QVERIFY(history.undo().ok());
        QVERIFY(!history.canUndo());
        QVERIFY(history.canRedo());
        QVERIFY(history.redo().ok());
        QVERIFY(history.canUndo());
        QVERIFY(!history.canRedo());
    }

    // A provider whose windows are not Claude's: the report, the budgets and the
    // alerts follow what it declares, and know no id of any real provider.
    void reportsTheWindowsAProviderDeclares() {
        FakeUsageStore store;
        FakeFitCache cache;
        const FakeProvider provider;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const std::int64_t now = 1'000'000'000'000;
        const FakeClock clock(now);
        Message m;
        m.ts = now - Hour;
        m.project = "/p/a";
        m.session = "s1";
        m.family = "any";
        m.tokens.output = 1000;
        store.responses = {m};
        Reading week;
        week.ts = now - Hour;
        week.window = "fake.week";
        week.percent = 30;
        week.resetsAt = now + (24 * Hour);
        week.source = "poll";
        week.provider = "fake";
        Reading day = week;
        day.window = "fake.day";
        day.percent = 50;
        day.resetsAt = now + (2 * Hour);
        store.stored = {week, day};

        Budgets budgets;
        budgets.set("/p/a", Budget::of({{"fake.day", 40}}));
        const ReportService reports(provider, store, cache, names, clock);
        const Report r = reports.build(budgets);

        QCOMPARE(r.windows.size(), 2);
        QCOMPARE(r.primary().spec.id, QString("fake.week"));
        QCOMPARE(r.window("fake.week")->current, 30.0);
        QCOMPARE(r.window("fake.day")->current, 50.0);
        // The window starts a length before it resets, whatever its length is.
        QCOMPARE(r.window("fake.day")->start, now + (2 * Hour) - (24 * Hour));
        const ProjectUsage *a = r.find("/p/a");
        QVERIFY(a);
        QCOMPARE(a->usage("fake.day").budget, 40.0);
        QCOMPARE(a->usage("fake.day").state(), QString("over"));
        QCOMPARE(a->usage("fake.week").state(), QString("none"));
        QCOMPARE(a->state(), QString("over"));
        QVERIFY(qAbs(a->remaining()) < 1e-9);
        QCOMPARE(a->primaryByModel.size(), 1);

        // The JSON has a key per declared window, none for any other.
        const QJsonObject json = reportJson(r);
        QVERIFY(json.contains("fake.week") && json.contains("fake.day"));
        QVERIFY(!json.contains("weekly") && !json.contains("fable"));
        QCOMPARE(json.value("windows").toArray().size(), 2);
        const QJsonObject project = json.value("projects").toArray().first().toObject();
        QCOMPARE(project.value("fake.day").toObject().value("state").toString(), QString("over"));
        QVERIFY(project.contains("fake.weekByModel"));
        QVERIFY(project.contains("byModel"));

        // Alerts name the provider's label, once per window.
        FakeNotificationLog log;
        FakeNotifier notifier;
        NotificationService service(provider, reports, log, notifier);
        QCOMPARE(service.notifyBudgets(budgets), 1);
        QVERIFY(notificationText(notifier.sent.first()).title.contains("day"));
        QCOMPARE(service.notifyBudgets(budgets), 0);
    }

    // Within a window a project's tokens only grow, so its share must not
    // move when it stops: not when the calibration refits (the fitted rate
    // applied to everything already sent), and not while there is no fit and
    // the plan's reading is split by what each project used.
    void aStoppedProjectsShareHoldsWhileOthersWork_data() {
        QTest::addColumn<int>("steps");
        QTest::addColumn<int>("rateFalls");  // after this step
        QTest::newRow("calibrated") << 16 << 8;
        QTest::newRow("uncalibrated") << 5 << 2;
    }
    void aStoppedProjectsShareHoldsWhileOthersWork() {
        QFETCH(int, steps);      // NOLINT(misc-const-correctness): QFETCH declares it
        QFETCH(int, rateFalls);  // NOLINT(misc-const-correctness): QFETCH declares it
        PlanWeek w;
        FakeClock clock(w.start);
        const ReportService reports(w.provider, w.store, w.cache, w.names, clock);
        Budgets budgets;
        budgets.set("/p/stopped", Budget::of({{"fake.week", 8}}));
        double held = -1;
        double busy = 0;
        for (int k = 1; k <= steps; ++k) {
            // The rate the plan charges falls part of the way through, so a
            // fit or a split that starts from the first part is wrong about the rest.
            const double rate = k <= rateFalls ? 5 : 2.5;
            w.step(k, "/p/busy", 1, rate);
            if (k == 2)
                w.step(k, "/p/stopped", 2, rate);
            if (k < 2)
                continue;
            clock.set(w.start + (2 * Hour * k) + (10 * Minute));
            const Report r = reports.build(budgets, {{}, true});
            const WindowUsage stopped = r.find("/p/stopped")->usage("fake.week");
            const WindowUsage worker = r.find("/p/busy")->usage("fake.week");
            if (held < 0)
                held = stopped.percent;
            QVERIFY2(qAbs(stopped.percent - held) < 1e-9,
                     qPrintable(QString("step %1: %2 became %3").arg(k).arg(held).arg(stopped.percent)));
            QCOMPARE(stopped.state(), QString("over"));
            QVERIFY2(worker.percent >= busy - 1e-9, qPrintable(QString("step %1: busy fell").arg(k)));
            busy = worker.percent;
        }
        QVERIFY(held > 8);
    }

    // Usage that is already imported while the plan's readings are still
    // coming in (a fresh install reading weeks of history, the daemon catching
    // up) must stay with its projects as the reading rises: shares held from an
    // earlier, lower reading must not push the rest to "elsewhere".
    void importedUsageStaysWithItsProjectsAsTheReadingRises() {
        PlanWeek w;
        const std::int64_t now = w.start + (20 * Hour);
        const FakeClock clock(now);
        const ReportService reports(w.provider, w.store, w.cache, w.names, clock);
        const Budgets budgets;
        // Everything the projects sent is in the store before any report.
        for (int k = 0; k < 8; ++k) {
            w.store.responses.append(PlanWeek::response(w.start + (2 * Hour * k) + Hour, "/p/a", 3));
            w.store.responses.append(PlanWeek::response(w.start + (2 * Hour * k) + Hour + (10 * Minute), "/p/b", 1));
        }
        // The readings come in one at a time, a report after each.
        Report last;
        for (int k = 1; k <= 8; ++k) {
            w.read(w.start + (2 * Hour * k) + (30 * Minute), k == 8 ? 65.0 : 8.0 * k);
            last = reports.build(budgets);
        }
        const WindowState *week = last.window("fake.week");
        QVERIFY(week);
        QCOMPARE(week->current, 65.0);
        const double a = last.find("/p/a")->usage("fake.week").percent;
        const double b = last.find("/p/b")->usage("fake.week").percent;
        QVERIFY2(week->elsewhere < 1.0, qPrintable(QString("elsewhere is %1 of 65").arg(week->elsewhere)));
        QVERIFY2(qAbs((a + b) - 65.0) < 1.0, qPrintable(QString("%1 + %2 is not the plan's 65").arg(a).arg(b)));
        QVERIFY2(qAbs(a - (3 * b)) < 1.0, qPrintable(QString("a %1 should be 3 times b %2").arg(a).arg(b)));
    }

    // The plan's current level is the highest reading of the window: a
    // reading dated a week before it, or one every other session contradicts,
    // must not become it, and the usage must stay with its projects.
    void foreignReadingsDoNotSetTheLevelOrTheElsewhere() {
        PlanWeek w;
        const std::int64_t now = w.start + (20 * Hour);
        const FakeClock clock(now);
        const ReportService reports(w.provider, w.store, w.cache, w.names, clock);
        const Budgets budgets;
        const auto foreign = [&](std::int64_t ts, double percent, const char *session) {
            w.read(ts, percent);
            w.store.stored.last().session = session;
        };
        foreign(w.start - (3LL * 24 * Hour), 17, "old");
        for (int k = 0; k < 8; ++k) {
            w.store.responses.append(PlanWeek::response(w.start + (2 * Hour * k) + Hour, "/p/a", 3));
            w.store.responses.append(PlanWeek::response(w.start + (2 * Hour * k) + Hour + (10 * Minute), "/p/b", 1));
        }
        Report last;
        for (int k = 1; k <= 8; ++k) {
            const std::int64_t at = w.start + (2 * Hour * k) + (30 * Minute);
            if (k == 5) {
                foreign(at, 60, "spike");
                foreign(at + Minute, 8.0 * k, "x");
                foreign(at + (2 * Minute), 8.0 * k, "y");
                foreign(at + (3 * Minute), 8.0 * k, "z");
            }
            w.read(at + (10 * Minute), 8.0 * k);
            last = reports.build(budgets);
            const WindowState *week = last.window("fake.week");
            QVERIFY(week);
            QVERIFY2(qAbs(week->current - (8.0 * k)) < 1e-9,
                     qPrintable(QString("step %1: the plan reads %2").arg(k).arg(week->current)));
        }
        const WindowState *week = last.window("fake.week");
        QVERIFY2(week->elsewhere < 1.0, qPrintable(QString("elsewhere is %1 of 64").arg(week->elsewhere)));
    }

    // One wrong high reading early in a window used to hide every real one
    // below it: the level only rose, so the whole climb up to the wrong
    // number was ignored and one step held two days of usage. Usage never goes
    // down within a window, so readings that can't all be true are not.
    void aStrayHighReadingDoesNotHideTheRealClimb() {
        PlanWeek w;
        const std::int64_t day = 24 * Hour;
        const auto session = [&](std::int64_t ts, double percent) {
            w.read(ts, percent);
            w.store.stored.last().session = "other";
            w.store.stored.last().source = "statusline";
        };
        // Another account's levels, filed under this week's reset.
        session(w.start + (4 * Hour), 64);
        session(w.start + day, 5);
        session(w.start + day + Hour, 62);
        session(w.start + day + (2 * Hour), 4);
        // From day 2 the plan's own record reads every half hour: 1 to 90 over two days.
        std::vector<Sample> samples;
        samples.reserve(96);
        for (std::int64_t k = 0; k < 96; ++k) {
            const std::int64_t at = w.start + (2 * day) + (k * 30 * Minute);
            w.read(at, 1 + (89.0 * static_cast<double>(k) / 95));
            w.store.stored.last().source = "omarchy";
            w.store.responses.append(PlanWeek::response(at - (5 * Minute), "/p/a", 1));
            samples.push_back({at - (5 * Minute), "any", 1000});
        }
        const std::vector<Reading> readings(w.store.stored.cbegin(), w.store.stored.cend());
        const WindowSpec &week = w.provider.info().windows.front();
        const auto steps = Calibration::steps(readings, 0.5, week.length);
        QVERIFY(steps.size() > 80);
        QVERIFY(steps.front().to >= w.start + (2 * day));
        const Fit fit = Calibration::fit(week, w.provider.info().prices, readings, samples, 0.5);
        QVERIFY(fit.calibrated);
        QVERIFY2(fit.rmse < 0.1, qPrintable(QString("rmse is %1").arg(fit.rmse)));
        const FakeClock clock(w.start + (4 * day) + Hour);
        const ReportService reports(w.provider, w.store, w.cache, w.names, clock);
        const Report report = reports.build(Budgets());
        const WindowState *state = report.window("fake.week");
        QVERIFY(state);
        QCOMPARE(state->current, 90.0);
        QVERIFY2(state->elsewhere < 2.0, qPrintable(QString("elsewhere is %1 of 90").arg(state->elsewhere)));
    }

    // A status line a point or two behind the plan is stale, not wrong: it
    // doesn't knock out the true readings around it, however many there are.
    void staleLowReadingsDoNotCostTheTrueHighOnes() {
        const std::int64_t reset = 1000 * Hour;
        const std::int64_t t = reset - Week + (10 * Hour);
        const auto from = [&](std::int64_t ts, double percent, const char *session, const char *source) {
            Reading r = reading(ts, "weekly", percent, reset, source);
            r.session = session;
            return r;
        };
        const std::vector<Reading> readings{from(t, 58, "x", "statusline"),
                                            from(t + Hour, 60, "", "omarchy"),
                                            from(t + (2 * Hour), 58, "x", "statusline"),
                                            from(t + (3 * Hour), 59, "x", "statusline"),
                                            from(t + (4 * Hour), 58, "x", "statusline"),
                                            from(t + (5 * Hour), 58, "x", "statusline"),
                                            from(t + (6 * Hour), 61, "", "omarchy")};
        QCOMPARE(Calibration::credible(readings, Week).size(), readings.size());
        // Further behind than that, and it is not a lag.
        std::vector<Reading> far = readings;
        far[2].percent = 40;
        far[3].percent = 40;
        const auto kept = Calibration::credible(far, Week);
        QCOMPARE(kept.size(), std::size_t(5));
        for (const Reading &r : kept)
            QVERIFY(r.percent >= 58);
    }

    // The plan's record is the account's truth: where a status line disagrees
    // with it, the line goes, however many of them there are. A run of stale
    // lines far under the plan's level must not outvote its readings, and a
    // line above what the record reads later was never reached.
    void thePlansRecordOutranksStatusLinesThatDisagreeWithIt() {
        const std::int64_t reset = 1000 * Hour;
        const std::int64_t t = reset - Week + (10 * Hour);
        const auto from = [&](std::int64_t ts, double percent, const char *session, const char *source) {
            Reading r = reading(ts, "weekly", percent, reset, source);
            r.session = session;
            return r;
        };
        std::vector<Reading> readings{from(t, 40, "x", "statusline"), from(t + Hour, 60, "", "omarchy")};
        readings.reserve(10);
        // Six stale lines, well under the record's level, would form the longer chain.
        for (std::int64_t k = 2; k < 8; ++k)
            readings.push_back(from(t + (k * Hour), 45 + static_cast<double>(k), "x", "statusline"));
        // One above what the record reads next.
        readings.push_back(from(t + (4 * Hour) + Minute, 70, "y", "statusline"));
        readings.push_back(from(t + (9 * Hour), 61, "", "omarchy"));
        const auto kept = Calibration::credible(readings, Week);
        std::vector<double> levels;
        levels.reserve(kept.size());
        for (const Reading &r : kept)
            levels.push_back(r.percent);
        QCOMPARE(levels, (std::vector<double>{40, 60, 61}));
        // A line within a point or two of the record is stale, not wrong: it stays.
        readings = {from(t, 58, "x", "statusline"), from(t + Hour, 60, "", "omarchy"),
                    from(t + (2 * Hour), 58, "x", "statusline"), from(t + (3 * Hour), 61, "", "omarchy")};
        QCOMPARE(Calibration::credible(readings, Week).size(), readings.size());
    }

    // The plan's own record alone is already a rising run: nothing changes.
    void aWindowOfThePlansRecordAloneIsUnchanged() {
        const std::int64_t reset = 1000 * Hour;
        const std::int64_t t = reset - Week + Hour;
        std::vector<Reading> readings;
        readings.reserve(41);
        for (std::int64_t k = 0; k < 40; ++k)
            readings.push_back(
                reading(t + (k * 20 * Minute), "weekly", std::floor(static_cast<double>(k) / 3), reset, "omarchy"));
        const auto kept = Calibration::credible(readings, Week);
        QCOMPARE(kept.size(), readings.size());
        // A limit message is kept even where it doesn't fit the rise.
        readings.push_back(reading(t + (30 * Hour), "weekly", 3, reset, "limit"));
        QCOMPARE(Calibration::credible(readings, Week).size(), readings.size());
    }

    // A project first seen after others hold shares only gets what is left of
    // the plan's reading: together they never add up to more than it.
    void aNewProjectOnlyGetsWhatTheHeldSharesLeave() {
        PlanWeek w;
        FakeClock clock(w.start);
        const ReportService reports(w.provider, w.store, w.cache, w.names, clock);
        const Budgets budgets;
        w.step(1, "/p/a", 1, 40);
        clock.set(w.start + (2 * Hour) + (10 * Minute));
        const Report first = reports.build(budgets);
        QCOMPARE(first.find("/p/a")->usage("fake.week").percent, 40.0);
        w.step(2, "/p/b", 1, 10);
        clock.set(w.start + (4 * Hour) + (10 * Minute));
        const Report second = reports.build(budgets);
        const double a = second.find("/p/a")->usage("fake.week").percent;
        const double b = second.find("/p/b")->usage("fake.week").percent;
        QVERIFY(a >= 40.0 - 1e-9);
        QVERIFY2(a + b <= 50.0 + 1e-9, qPrintable(QString("%1 + %2 is over the plan's 50").arg(a).arg(b)));
    }

    // Held shares, the default budget and the reserve work on the same report:
    // a project's held share still counts toward its budget, and the reserve
    // line comes from the window total, not from any one project.
    void heldSharesAndTheReserveCompose() {
        PlanWeek w;
        FakeClock clock(w.start);
        const ReportService reports(w.provider, w.store, w.cache, w.names, clock);
        Budgets budgets;
        budgets.setDefaultBudget(Budget::of({{"fake.week", 30}}));
        budgets.setReserve(Budget::of({{"fake.week", 20}}));
        budgets.setReserveUser("/p/a", true);
        w.step(1, "/p/a", 1, 40);
        clock.set(w.start + (2 * Hour) + (10 * Minute));
        QCOMPARE(reports.build(budgets).find("/p/a")->usage("fake.week").percent, 40.0);
        w.step(2, "/p/b", 1, 10);
        clock.set(w.start + (4 * Hour) + (10 * Minute));
        const Report r = reports.build(budgets);
        const WindowState *week = r.window("fake.week");
        QVERIFY(week);
        // The line is 100 - 20 of the window total; the plan is at 50.
        QCOMPARE(week->reserve, 20.0);
        QCOMPARE(week->reserveLine(), 80.0);
        QCOMPARE(week->reserveState(), QString("ok"));
        const WindowUsage a = r.find("/p/a")->usage("fake.week");
        const WindowUsage b = r.find("/p/b")->usage("fake.week");
        // A's held share is still over its default budget.
        QVERIFY(a.percent >= 40.0 - 1e-9);
        QVERIFY(a.budgetDefault);
        QCOMPARE(a.state(), QString("over"));
        QCOMPARE(b.budget, 30.0);
        QCOMPARE(b.reserveRoom, 80.0 - week->current);
        // A reserve user is held back by its own budget alone.
        QCOMPARE(a.reserveRoom, -1.0);
    }

    // Resets drift between sources: a window that starts later than before is
    // still the same one, and what a project sent in the part that dropped out
    // must not hide the usage that comes next.
    void aWindowStartThatDriftsForwardStillCountsNewUsage() {
        PlanWeek w;
        FakeClock clock(w.start);
        const ReportService reports(w.provider, w.store, w.cache, w.names, clock);
        const Budgets budgets;
        w.store.responses.append(PlanWeek::response(w.start + (30 * Minute), "/p/a", 1));
        w.level = 5;
        w.step(1, "/p/a", 1, 5);
        clock.set(w.start + (2 * Hour) + (10 * Minute));
        const double before = reports.build(budgets).find("/p/a")->usage("fake.week").percent;
        w.resetsAt += Hour;  // the next source puts the reset an hour later
        w.step(2, "/p/a", 1, 5);
        clock.set(w.start + (4 * Hour) + (10 * Minute));
        const double after = reports.build(budgets).find("/p/a")->usage("fake.week").percent;
        QVERIFY2(after > before + 1e-9, qPrintable(QString("%1 did not grow from %2").arg(after).arg(before)));
    }

    // Reports are built by the daemon, the hook, the status line, MCP and the
    // window, each in a process (a connection) of its own, so a writer can
    // hold a report older than what another stored.
    void theStoreKeepsTheHigherSharesWhoeverWritesLast_data() {
        QTest::addColumn<bool>("higherFirst");
        QTest::newRow("higher first") << true;
        QTest::newRow("lower first") << false;
    }
    void theStoreKeepsTheHigherSharesWhoeverWritesLast() {
        QFETCH(bool, higherFirst);  // NOLINT(misc-const-correctness): QFETCH declares it
        const QTemporaryDir dir;
        SqliteStore one(dir.filePath("allot.db"));
        SqliteStore two(dir.filePath("allot.db"));
        QCOMPARE(one.loadShares("claude", "main", "weekly").start, std::int64_t(0));
        const auto written = [](double percent, double units) {
            WindowShares shares;
            shares.start = 1234;
            shares.projects["/p/a"] = {percent, {{"opus", units}}};
            return shares;
        };
        if (higherFirst) {
            QVERIFY(!one.saveShares("claude", "main", "weekly", written(12.5, 300)).failed);
            QVERIFY(!two.saveShares("claude", "main", "weekly", written(9, 200)).failed);
        } else {
            QVERIFY(!two.saveShares("claude", "main", "weekly", written(9, 200)).failed);
            QVERIFY(!one.saveShares("claude", "main", "weekly", written(12.5, 300)).failed);
        }
        for (const SqliteStore *store : {&one, &two}) {
            const WindowShares loaded = store->loadShares("claude", "main", "weekly");
            QCOMPARE(loaded.start, std::int64_t(1234));
            QCOMPARE(loaded.projects.at("/p/a").percent, 12.5);
            QCOMPARE(loaded.projects.at("/p/a").counted.at("opus"), 300.0);
            QVERIFY(store->loadShares("claude", "main", "day").projects.empty());
        }
        // A later window starts over; an earlier one is a stale writer's and is dropped.
        WindowShares next = written(1, 10);
        next.start = 1234 + Week;
        QVERIFY(!two.saveShares("claude", "main", "weekly", next).failed);
        QVERIFY(!one.saveShares("claude", "main", "weekly", written(50, 900)).failed);
        const WindowShares now = one.loadShares("claude", "main", "weekly");
        QCOMPARE(now.start, 1234 + Week);
        QCOMPARE(now.projects.at("/p/a").percent, 1.0);
        // A stale writer is told its own shares, not the newer window's.
        QCOMPARE(one.saveShares("claude", "main", "weekly", written(50, 900)).start, std::int64_t(1234));
    }

    // Two reports built from the same stored shares can each spend the room
    // the reading leaves on a different project. Merged by a per-project
    // maximum the shares would add up to more than the reading.
    void sharesSavedFromTheSameStateNeverExceedTheReading() {
        const QTemporaryDir dir;
        SqliteStore one(dir.filePath("allot.db"));
        SqliteStore two(dir.filePath("allot.db"));
        FakeFitCache fake;
        const auto shares = [](double a, double b) {
            WindowShares s;
            s.start = 1234;
            s.projects["/p/a"] = {a, {}};
            s.projects["/p/b"] = {b, {}};
            return s;
        };
        const auto total = [](const WindowShares &s) {
            double sum = 0;
            for (const auto &entry : s.projects)
                sum += entry.second.percent;
            return sum;
        };
        for (FitCache *cache : std::initializer_list<FitCache *>{&one, &fake}) {
            FitCache &other = cache == &one ? static_cast<FitCache &>(two) : *cache;
            cache->saveShares("claude", "main", "weekly", shares(15, 5), 20);
            // The reading has risen to 40. One report lifts a, another has imported usage for b.
            cache->saveShares("claude", "main", "weekly", shares(30, 10), 40);
            const WindowShares returned = other.saveShares("claude", "main", "weekly", shares(15, 25), 40);
            const WindowShares loaded = other.loadShares("claude", "main", "weekly");
            QVERIFY2(total(loaded) <= 40 + 1e-9, qPrintable(QString("%1 is more than the reading").arg(total(loaded))));
            QCOMPARE(returned, loaded);                         // the writer is told what was stored
            QVERIFY(loaded.projects.at("/p/a").percent >= 30);  // nobody's fell
            QVERIFY(loaded.projects.at("/p/b").percent >= 10);
            // A reading that has not changed leaves a full set as it is.
            cache->saveShares("claude", "main", "weekly", loaded, 40);
            QCOMPARE(other.loadShares("claude", "main", "weekly"), loaded);
        }
    }

    // The plan's reading can fall within a window. Shares stored from before
    // the fall add up to more than it, and merged by the larger of each they
    // would stay that high until the window ended.
    void sharesAboveALowerReadingAreReplaced() {
        const QTemporaryDir dir;
        SqliteStore store(dir.filePath("allot.db"));
        FakeFitCache fake;
        const auto shares = [](double a, double b, double units) {
            WindowShares s;
            s.start = 1234;
            s.projects["/p/a"] = {a, {{"opus", units}}};
            s.projects["/p/b"] = {b, {{"opus", units}}};
            return s;
        };
        for (FitCache *cache : std::initializer_list<FitCache *>{&store, &fake}) {
            const auto save = [cache](const WindowShares &s, double reading) {
                const WindowShares saved = cache->saveShares("claude", "main", "weekly", s, reading);
                QVERIFY(!saved.failed);
                QCOMPARE(saved, cache->loadShares("claude", "main", "weekly"));
            };
            const WindowShares high = shares(30, 22, 300);
            save(high, 52);
            // Shares that don't fit the lower reading either, or come without one, replace nothing.
            save(shares(20, 20, 200), 25);
            QCOMPARE(cache->loadShares("claude", "main", "weekly"), high);
            save(shares(15, 10, 200), -1);
            QCOMPARE(cache->loadShares("claude", "main", "weekly"), high);
            // Ones that fit do, with the units they were worked out from.
            const WindowShares fresh = shares(15, 10, 200);
            save(fresh, 25);
            QCOMPARE(cache->loadShares("claude", "main", "weekly"), fresh);
            // Within the reading, a stale writer still can't lower a share.
            save(shares(9, 10, 100), 25);
            QCOMPARE(cache->loadShares("claude", "main", "weekly"), fresh);
        }
    }

    // Projects that tie on share, usage and last activity list in path order,
    // whatever order they were stored or seen in, so output is the same every run.
    void projectsThatTieListByPath() {
        PlanWeek w;
        const std::int64_t at = w.start + Hour;
        for (const char *path : {"/p/c", "/p/a", "/p/b"})
            w.store.responses.append(PlanWeek::response(at, path, 3));
        w.read(at + Hour, 30);
        const FakeClock clock(at + (2 * Hour));
        const ReportService reports(w.provider, w.store, w.cache, w.names, clock);
        const Report r = reports.build(Budgets());
        QCOMPARE(r.projects.size(), 3U);
        QCOMPARE(r.projects[0].usage("fake.week").percent, r.projects[2].usage("fake.week").percent);
        QCOMPARE(r.projects[0].path, std::string("/p/a"));
        QCOMPARE(r.projects[1].path, std::string("/p/b"));
        QCOMPARE(r.projects[2].path, std::string("/p/c"));
    }

    // Each project is held as it was before a merge, so merging, unmerging and
    // merging again gives back the same shares: the merged project's is the
    // sum, and nobody keeps the other's.
    void mergingAndUnmergingKeepsEachProjectsShare() {
        PlanWeek w;
        w.step(1, "/p/a", 1, 5);
        w.step(2, "/p/b", 2, 5);
        const FakeClock clock(w.start + (4 * Hour) + (10 * Minute));
        const ReportService reports(w.provider, w.store, w.cache, w.names, clock);
        const auto share = [&](const Report &r, const QString &path) {
            return r.find(toStd(path))->usage("fake.week").percent;
        };
        Budgets budgets;
        const Report split = reports.build(budgets);
        const double a = share(split, "/p/a");
        const double b = share(split, "/p/b");
        QVERIFY(a > 0 && b > a);
        for (int round = 0; round < 2; ++round) {
            QVERIFY(!budgets.merge("/p/b", "/p/a").has_value());
            // Usage while merged is the merged project's.
            const Report merged = reports.build(budgets);
            QVERIFY(qAbs(share(merged, "/p/a") - (a + b)) < 1e-9);
            budgets.unmerge("/p/b");
            const Report again = reports.build(budgets);
            QVERIFY(qAbs(share(again, "/p/a") - a) < 1e-9);
            QVERIFY(qAbs(share(again, "/p/b") - b) < 1e-9);
        }
    }

    // The plan's reading already holds what was used before it was taken:
    // a level that is read again later is the total, with nothing added for
    // the usage between its first and its latest reading.
    void aWindowsTotalIsItsLatestReadingPlusOnlyWhatCameAfter() {
        PlanWeek w;
        for (int k = 1; k <= 8; ++k)
            w.step(k, "/p/busy", 1, 5);
        const std::int64_t reached = w.start + (16 * Hour);
        FakeClock clock(reached);
        const ReportService reports(w.provider, w.store, w.cache, w.names, clock);
        QCOMPARE(reports.build(Budgets(), {{}, true}).window("fake.week")->current, 40.0);

        // The same 40% is read again half an hour later; a response in between is in it.
        w.store.responses.append(PlanWeek::response(reached + (10 * Minute), "/p/busy", 0.2));
        w.read(reached + (30 * Minute), 40);
        clock.set(reached + (31 * Minute));
        Report r = reports.build(Budgets(), {{}, true});
        QCOMPARE(r.window("fake.week")->current, 40.0);
        QCOMPARE(r.window("fake.week")->reading, 40.0);

        // Usage after the reading is added at the fitted rate: 0.4 of a block
        // is 2 points, off by no more than the fit says it is.
        w.store.responses.append(PlanWeek::response(reached + (40 * Minute), "/p/busy", 0.4));
        clock.set(reached + (45 * Minute));
        r = reports.build(Budgets(), {{}, true});
        QVERIFY(r.window("fake.week")->fit.calibrated);
        QVERIFY(qAbs(r.window("fake.week")->current - 42.0) <= r.window("fake.week")->fit.rmse + 1e-6);
    }

    // A window with no share of its own follows the primary window's.
    void aWindowWithoutAShareFollowsThePrimaryOne() {
        const Budget weeklyOnly = Budget::of({{"weekly", 15}});
        QCOMPARE(weeklyOnly.effective("weekly", "weekly"), 15.0);
        QCOMPARE(weeklyOnly.effective("session", "weekly"), 15.0);
        QCOMPARE(weeklyOnly.effective("fable", "weekly"), 15.0);
        QVERIFY(!weeklyOnly.follows("weekly", "weekly"));
        QVERIFY(weeklyOnly.follows("session", "weekly"));
        // The explicit shares are all that is stored: following is never written.
        QCOMPARE(weeklyOnly.shares.size(), 1);

        // An explicit share wins, whether it is lower, higher, or equal.
        const Budget own = Budget::of({{"weekly", 15}, {"session", 40}, {"fable", 15}});
        QCOMPARE(own.effective("session", "weekly"), 40.0);
        QCOMPARE(own.effective("fable", "weekly"), 15.0);
        QVERIFY(!own.follows("session", "weekly"));
        QVERIFY(!own.follows("fable", "weekly"));  // equal to the weekly one, and still its own

        // Clearing an explicit share goes back to following.
        Budget cleared = own;
        cleared.setShare("session", -1);
        QCOMPARE(cleared.effective("session", "weekly"), 15.0);
        QVERIFY(cleared.follows("session", "weekly"));

        // Nothing to follow without a primary share, and a share in another
        // window doesn't make one.
        const Budget sessionOnly = Budget::of({{"session", 40}});
        QCOMPARE(sessionOnly.effective("weekly", "weekly"), -1.0);
        QCOMPARE(sessionOnly.effective("fable", "weekly"), -1.0);
        QVERIFY(!sessionOnly.follows("fable", "weekly"));
        QCOMPARE(Budget{}.effective("session", "weekly"), -1.0);

        // budgets.json holds the explicit shares and nothing else.
        Budgets budgets;
        budgets.set("/work/a", weeklyOnly);
        QCOMPARE(budgetsJson(budgets).value("projects").toObject().value("/work/a").toObject(),
                 (QJsonObject{{"weekly", 15}}));
    }

    // Which budget governs a merged project is decided on the explicit shares,
    // and following the primary window's share applies to the result.
    void mergedProjectsFollowTheGoverningBudgetsPrimaryShare() {
        Budgets budgets;
        budgets.set("/work/old", Budget::of({{"weekly", 40}, {"session", 10}}));
        budgets.set("/work/older", Budget::of({{"weekly", 25}}));
        QVERIFY(!budgets.merge("/work/old", "/work/target").has_value());
        QVERIFY(!budgets.merge("/work/older", "/work/target").has_value());

        // The target has no budget: the first merged project's governs, its
        // explicit session share wins and its fable share follows its weekly.
        Budget governing = budgets.effective("/work/target");
        QCOMPARE(governing.effective("weekly", "weekly"), 40.0);
        QCOMPARE(governing.effective("session", "weekly"), 10.0);
        QCOMPARE(governing.effective("fable", "weekly"), 40.0);
        QVERIFY(governing.follows("fable", "weekly"));
        QVERIFY(!governing.follows("session", "weekly"));

        // The target's own budget wins over all of them as a whole: the merged
        // project's session share doesn't leak in, and the window follows the
        // target's weekly one.
        budgets.set("/work/target", Budget::of({{"weekly", 30}}));
        governing = budgets.effective("/work/target");
        QCOMPARE(governing.effective("session", "weekly"), 30.0);
        QVERIFY(governing.follows("session", "weekly"));
        QCOMPARE(budgets.effective("/work/old").effective("session", "weekly"), 30.0);

        // Splitting restores the merged project's own explicit shares.
        budgets.unmerge("/work/old");
        QCOMPARE(budgets.effective("/work/old").effective("session", "weekly"), 10.0);
        QCOMPARE(budgets.effective("/work/old").effective("fable", "weekly"), 40.0);
    }

    // A provider whose primary window isn't Claude's: its other windows follow that one.
    void aProvidersOtherWindowsFollowItsPrimaryWindow() {
        FakeUsageStore store;
        FakeFitCache cache;
        const FakeProvider provider;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const std::int64_t now = 1'000'000'000'000;
        const FakeClock clock(now);
        Message m;
        m.ts = now - Hour;
        m.project = "/p/a";
        m.session = "s1";
        m.family = "any";
        m.tokens.output = 1000;
        store.responses = {m};
        Reading week;
        week.ts = now - Hour;
        week.window = "fake.week";
        week.percent = 30;
        week.resetsAt = now + (24 * Hour);
        week.source = "poll";
        week.provider = "fake";
        Reading day = week;
        day.window = "fake.day";
        day.percent = 50;
        day.resetsAt = now + (2 * Hour);
        store.stored = {week, day};
        const ReportService reports(provider, store, cache, names, clock);

        // Only the primary window has a share: the day window follows it and is over.
        Budgets budgets;
        budgets.set("/p/a", Budget::of({{"fake.week", 40}}));
        Report r = reports.build(budgets);
        const ProjectUsage *a = r.find("/p/a");
        QVERIFY(a);
        QCOMPARE(a->usage("fake.week").budget, 40.0);
        QVERIFY(a->usage("fake.week").budgetFollows.empty());
        QCOMPARE(a->usage("fake.day").budget, 40.0);
        QCOMPARE(a->usage("fake.day").budgetFollows, QString("fake.week"));
        QCOMPARE(a->usage("fake.day").state(), QString("over"));
        QCOMPARE(a->usage("fake.week").state(), QString("ok"));
        const QJsonObject project = reportJson(r).value("projects").toArray().first().toObject();
        QCOMPARE(project.value("fake.day").toObject().value("budget").toDouble(), 40.0);
        QCOMPARE(project.value("fake.day").toObject().value("budgetSource").toString(), QString("follows"));
        QCOMPARE(project.value("fake.day").toObject().value("budgetFollows").toString(), QString("fake.week"));
        QCOMPARE(project.value("fake.week").toObject().value("budgetSource").toString(), QString("explicit"));

        // The alert names the day window, which only follows.
        FakeNotificationLog log;
        FakeNotifier notifier;
        NotificationService service(provider, reports, log, notifier);
        QCOMPARE(service.notifyBudgets(budgets), 1);
        QVERIFY(notificationText(notifier.sent.first()).title.contains("day"));

        // An explicit share wins over the followed one, even when it is the same number.
        budgets.set("/p/a", Budget::of({{"fake.week", 40}, {"fake.day", 90}}));
        r = reports.build(budgets);
        QCOMPARE(r.find("/p/a")->usage("fake.day").budget, 90.0);
        QVERIFY(r.find("/p/a")->usage("fake.day").budgetFollows.empty());
        QCOMPARE(r.find("/p/a")->usage("fake.day").state(), QString("ok"));
        budgets.set("/p/a", Budget::of({{"fake.week", 40}, {"fake.day", 40}}));
        QVERIFY(reports.build(budgets).find("/p/a")->usage("fake.day").budgetFollows.empty());

        // A budget with no primary share leaves the other windows without one.
        budgets.set("/p/a", Budget::of({{"fake.day", 90}}));
        QCOMPARE(reports.build(budgets).find("/p/a")->usage("fake.week").budget, -1.0);

        // A window that has no reading isn't listed for a budget it only follows.
        budgets.set("/p/a", Budget::of({{"fake.week", 40}}));
        store.stored = {week};
        r = reports.build(budgets);
        QVERIFY(!r.window("fake.day")->known);
        QCOMPARE(r.find("/p/a")->usage("fake.day").state(), QString("none"));
        QVERIFY(!r.find("/p/a")->lists(*r.window("fake.day")));
        QVERIFY(!r.find("/p/a")->listsCompactly(*r.window("fake.day")));
    }

    // The inherited share holds for the window running now, not an ended one:
    // heavy use before the 5-hour-style window's reset is no reason to block.
    void aFollowedBudgetIgnoresUsageFromAnEndedOnUseWindow() {
        FakeUsageStore store;
        FakeFitCache cache;
        FakeProvider provider;
        provider.declared.windows[1].reset = WindowSpec::Reset::OnUse;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const std::int64_t now = 1'000'000'000'000;
        const FakeClock clock(now);
        Fit fit;
        fit.window = "fake.day";
        fit.perUnit = {{"any", 0.01}};
        fit.calibrated = true;
        cache.fits.insert("fake.main.fake.day", {fit, now});
        Reading day;
        day.ts = now - (3 * Hour);
        day.window = "fake.day";
        day.percent = 90;
        day.resetsAt = now - Hour;
        day.source = "poll";
        day.provider = "fake";
        store.stored = {day};
        Message heavy;
        heavy.ts = now - (2 * Hour);
        heavy.project = "/p/a";
        heavy.session = "s1";
        heavy.family = "any";
        heavy.tokens.output = 1000;  // 50 points, over the weekly share it follows
        Message fresh = heavy;
        fresh.ts = now - (30LL * 60 * 1000);
        fresh.tokens.output = 100;  // 5 points: the window running now
        store.responses = {heavy, fresh};
        Budgets budgets;
        budgets.set("/p/a", Budget::of({{"fake.week", 40}}));
        const ReportService reports(provider, store, cache, names, clock);
        const Report r = reports.build(budgets);
        const WindowUsage u = r.find("/p/a")->usage("fake.day");
        QCOMPARE(u.budget, 40.0);
        QCOMPARE(u.budgetFollows, QString("fake.week"));
        QVERIFY(qAbs(u.percent - 5) < 1e-6);
        QCOMPARE(u.state(), QString("ok"));
        QCOMPARE(r.find("/p/a")->state(), QString("ok"));
    }

    // A followed share holds on a window the account has: one that runs on an
    // account that read it lately is listed and enforced, one the account no
    // longer has (only old readings) is neither, whatever the usage.
    void aFollowedBudgetAppliesOnlyWhereTheAccountHasTheWindow() {
        FakeUsageStore store;
        FakeFitCache cache;
        FakeProvider provider;
        provider.declared.windows[1].reset = WindowSpec::Reset::OnUse;
        provider.declared.windows[1].show = WindowSpec::Show::WhenUsed;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const std::int64_t now = 1'000'000'000'000;
        const FakeClock clock(now);
        Fit fit;
        fit.window = "fake.day";
        fit.perUnit = {{"any", 0.01}};
        fit.calibrated = true;
        cache.fits.insert("fake.main.fake.day", {fit, now});
        Reading day;
        day.window = "fake.day";
        day.percent = 90;
        day.source = "poll";
        day.provider = "fake";
        Message heavy;
        heavy.ts = now - (30LL * 60 * 1000);
        heavy.project = "/p/a";
        heavy.session = "s1";
        heavy.family = "any";
        heavy.tokens.output = 1000;  // 50 points, over the 40 it follows
        store.responses = {heavy};
        Budgets budgets;
        budgets.set("/p/a", Budget::of({{"fake.week", 40}}));
        const ReportService reports(provider, store, cache, names, clock);

        // Read lately, ended, and running again on the response since: available.
        day.ts = now - (3 * Hour);
        day.resetsAt = now - Hour;
        store.stored = {day};
        Report r = reports.build(budgets);
        const ProjectUsage *a = r.find("/p/a");
        QVERIFY(!r.window("fake.day")->known);
        QVERIFY(r.window("fake.day")->available());
        QCOMPARE(a->usage("fake.day").budget, 40.0);
        QCOMPARE(a->usage("fake.day").state(), QString("over"));
        QVERIFY(a->lists(*r.window("fake.day")));
        QVERIFY(a->listsCompactly(*r.window("fake.day")));

        // Only readings from days ago: the account dropped the window.
        day.ts = now - (72 * Hour);
        day.resetsAt = now - (71 * Hour);
        store.stored = {day};
        r = reports.build(budgets);
        a = r.find("/p/a");
        QVERIFY(!r.window("fake.day")->available());
        QCOMPARE(a->usage("fake.day").budget, -1.0);
        QCOMPARE(a->usage("fake.day").state(), QString("none"));
        QCOMPARE(a->state(), QString("none"));
        QCOMPARE(a->remaining(), -1.0);
        QVERIFY(!a->lists(*r.window("fake.day")));
        QVERIFY(!a->listsCompactly(*r.window("fake.day")));
        // An explicit share there is still held.
        budgets.set("/p/a", Budget::of({{"fake.week", 40}, {"fake.day", 40}}));
        QCOMPARE(reports.build(budgets).find("/p/a")->usage("fake.day").budget, 40.0);

        // The newest reading counts as lately read, not the highest one: with a
        // 5-hour window, readings at h89 (90%) and h93 (80%) that both reset at
        // h94 and a response at h99, at h100, the window runs.
        provider.declared.windows[1].length = 5 * Hour;
        const std::int64_t h0 = now - (100 * Hour);
        cache.fits.insert("fake.main.fake.day", {fit, now});
        Reading high = day;
        high.ts = h0 + (89 * Hour);
        high.percent = 90;
        high.resetsAt = h0 + (94 * Hour);
        Reading newest = high;
        newest.ts = h0 + (93 * Hour);
        newest.percent = 80;
        store.stored = {high, newest};
        heavy.ts = h0 + (99 * Hour);
        store.responses = {heavy};
        budgets.set("/p/a", Budget::of({{"fake.week", 40}}));
        r = reports.build(budgets);
        QVERIFY(r.window("fake.day")->available());
        QCOMPARE(r.find("/p/a")->usage("fake.day").budget, 40.0);
        QCOMPARE(r.find("/p/a")->usage("fake.day").budgetFollows, QString("fake.week"));
    }

    // A window that reads 0% on a plan that dropped it isn't listed for a share it only follows.
    void aFollowedBudgetDoesNotListAWindowThePlanHides() {
        FakeUsageStore store;
        FakeFitCache cache;
        FakeProvider provider;
        provider.declared.windows[1].show = WindowSpec::Show::WhenUsed;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const std::int64_t now = 1'000'000'000'000;
        const FakeClock clock(now);
        Reading week;
        week.ts = now - Hour;
        week.window = "fake.week";
        week.percent = 10;
        week.resetsAt = now + (24 * Hour);
        week.source = "poll";
        week.provider = "fake";
        Reading day = week;
        day.window = "fake.day";
        day.percent = 0;
        day.resetsAt = now + (2 * Hour);
        store.stored = {week, day};
        Budgets budgets;
        budgets.set("/p/a", Budget::of({{"fake.week", 40}}));
        const ReportService reports(provider, store, cache, names, clock);
        Report r = reports.build(budgets);
        QVERIFY(r.window("fake.day")->known);
        QVERIFY(!r.window("fake.day")->shown());
        QVERIFY(!r.find("/p/a")->lists(*r.window("fake.day")));
        QVERIFY(!r.find("/p/a")->listsCompactly(*r.window("fake.day")));
        // An explicit share on it is listed all the same.
        budgets.set("/p/a", Budget::of({{"fake.week", 40}, {"fake.day", 40}}));
        r = reports.build(budgets);
        QVERIFY(r.find("/p/a")->lists(*r.window("fake.day")));
    }

    // Alerts name a window by what the provider calls it in a sentence, never by its id.
    void alertsNameTheWindowByItsDeclaredTitle() {
        FakeUsageStore store;
        FakeFitCache cache;
        FakeProvider provider;
        provider.declared = ClaudeProvider::describe();
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const std::int64_t now = 1'000'000'000'000;
        const FakeClock clock(now);
        Message m;
        m.ts = now - Hour;
        m.project = "/p/a";
        m.session = "s1";
        m.family = "fable";
        m.model = "fable";
        m.tokens.output = 1000;
        store.responses = {m};
        Reading reading;
        reading.provider = "claude";
        reading.ts = now - Hour;
        reading.window = "fable";
        reading.percent = 50;
        reading.resetsAt = now + (24 * Hour);
        reading.source = "poll";
        store.stored = {reading};
        Budgets budgets;
        budgets.set("/p/a", Budget::of({{"fable", 5}}));
        const ReportService reports(provider, store, cache, names, clock);
        FakeNotificationLog log;
        FakeNotifier notifier;
        NotificationService service(provider, reports, log, notifier);
        QCOMPARE(service.notifyBudgets(budgets), 1);
        QCOMPARE(notificationText(notifier.sent.first()).title, QString("a is over its Fable budget"));
    }

    // A window that only starts with the next response has no successor when it ends.
    void aWindowThatStartsOnUseHasNoNextOneWhenItEnds() {
        FakeUsageStore store;
        FakeFitCache cache;
        FakeProvider provider;
        provider.declared.windows[1].reset = WindowSpec::Reset::OnUse;
        provider.declared.windows[1].show = WindowSpec::Show::WhenUsed;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const std::int64_t now = 1'000'000'000'000;
        const FakeClock clock(now);
        Reading day;
        day.ts = now - (3 * Hour);
        day.window = "fake.day";
        day.percent = 50;
        day.resetsAt = now - Hour;
        day.source = "poll";
        day.provider = "fake";
        store.stored = {day};
        const Report r = ReportService(provider, store, cache, names, clock).build(Budgets());
        QVERIFY(!r.window("fake.day")->known);
        QVERIFY(!r.window("fake.day")->shown());
        QCOMPARE(r.shownWindows().size(), 1);
        // The same window on a schedule starts over at its reset.
        provider.declared.windows[1].reset = WindowSpec::Reset::Scheduled;
        const Report scheduled = ReportService(provider, store, cache, names, clock).build(Budgets());
        QVERIFY(scheduled.window("fake.day")->known);
        QCOMPARE(scheduled.window("fake.day")->reading, 0.0);
    }

    // A window that starts with the next response, and ended: what was sent
    // before its reset doesn't count towards the one running now, whatever the
    // fit says it cost, so a budget on it can't hold up work for old usage.
    void anEndedOnUseWindowDoesNotCountUsageFromBeforeItsReset() {
        FakeUsageStore store;
        FakeFitCache cache;
        FakeProvider provider;
        provider.declared.windows[1].reset = WindowSpec::Reset::OnUse;
        provider.declared.windows[1].show = WindowSpec::Show::WhenUsed;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const std::int64_t now = 1'000'000'000'000;
        const FakeClock clock(now);
        // A calibrated fit: 0.01 points per unit, 5 units per output token.
        Fit fit;
        fit.window = "fake.day";
        fit.perUnit = {{"any", 0.01}};
        fit.calibrated = true;
        cache.fits.insert("fake.main.fake.day", {fit, now});
        Reading day;
        day.ts = now - (3 * Hour);
        day.window = "fake.day";
        day.percent = 90;
        day.resetsAt = now - Hour;
        day.source = "poll";
        day.provider = "fake";
        store.stored = {day};
        Message heavy;
        heavy.ts = now - (2 * Hour);
        heavy.project = "/p/a";
        heavy.session = "s1";
        heavy.family = "any";
        heavy.tokens.output = 1000;  // 50 points
        store.responses = {heavy};
        Budgets budgets;
        budgets.set("/p/a", Budget::of({{"fake.day", 40}}));
        const ReportService reports(provider, store, cache, names, clock);

        Report r = reports.build(budgets);
        QVERIFY(!r.window("fake.day")->known);
        QCOMPARE(r.find("/p/a")->usage("fake.day").percent, 0.0);
        QCOMPARE(r.find("/p/a")->usage("fake.day").tokens.output, std::int64_t(0));
        QCOMPARE(r.find("/p/a")->usage("fake.day").state(), QString("ok"));

        // The first response after the reset starts the next window, and only it counts.
        Message fresh = heavy;
        fresh.ts = now - (30LL * 60 * 1000);
        fresh.tokens.output = 100;  // 5 points
        store.responses = {heavy, fresh};
        r = reports.build(budgets);
        QVERIFY(qAbs(r.find("/p/a")->usage("fake.day").percent - 5) < 1e-6);
        QCOMPARE(r.find("/p/a")->usage("fake.day").tokens.output, std::int64_t(100));
        QCOMPARE(r.find("/p/a")->usage("fake.day").state(), QString("ok"));

        // A window that began after the reset and has run out too is over: nothing counts.
        fresh.ts = now - (25 * Hour);  // the window is a day long
        day.resetsAt = now - (26 * Hour);
        store.stored = {day};
        heavy.ts = now - (27 * Hour);
        store.responses = {heavy, fresh};
        r = reports.build(budgets);
        QCOMPARE(r.find("/p/a")->usage("fake.day").tokens.output, std::int64_t(0));
    }

    // An alert is told apart by the window's reset time, so a window worked out
    // from its first response (no reading of it) has to have its own.
    void eachInferredOnUseWindowHasItsOwnResetTime() {
        FakeUsageStore store;
        FakeFitCache cache;
        FakeProvider provider;
        provider.declared.windows[1].reset = WindowSpec::Reset::OnUse;
        provider.declared.windows[1].show = WindowSpec::Show::WhenUsed;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const std::int64_t now = 1'000'000'000'000;
        Fit fit;
        fit.window = "fake.day";
        fit.perUnit = {{"any", 0.01}};
        fit.calibrated = true;
        Reading day;
        day.ts = now - (3 * Hour);
        day.window = "fake.day";
        day.percent = 90;
        day.resetsAt = now - Hour;
        day.source = "poll";
        day.provider = "fake";
        store.stored = {day};
        Message first;
        first.ts = now - (30LL * 60 * 1000);
        first.project = "/p/a";
        first.session = "s1";
        first.family = "any";
        first.tokens.output = 1000;
        Budgets budgets;
        budgets.set("/p/a", Budget::of({{"fake.day", 40}}));
        FakeNotificationLog log;
        const auto alertFor = [&](const Report &r) {
            const WindowState *w = r.window("fake.day");
            return log.firstTime({"main:/p/a", "fake.day", w->resetsAt, 2, "fake"});
        };

        cache.fits.insert("fake.main.fake.day", {fit, now});
        store.responses = {first};
        const Report one = ReportService(provider, store, cache, names, FakeClock(now)).build(budgets);
        QVERIFY(!one.window("fake.day")->known);
        QCOMPARE(one.find("/p/a")->usage("fake.day").state(), QString("over"));
        QCOMPARE(one.window("fake.day")->resetsAt, first.ts + (24 * Hour));
        QVERIFY(alertFor(one));
        // Refreshed: the same window, the same alert.
        const Report again = ReportService(provider, store, cache, names, FakeClock(now + Hour)).build(budgets);
        QCOMPARE(again.window("fake.day")->resetsAt, one.window("fake.day")->resetsAt);
        QVERIFY(!alertFor(again));

        // With no reading of the window at all nothing is inferred, so no reset time is made up.
        store.stored = {};
        const Report none = ReportService(provider, store, cache, names, FakeClock(now)).build(budgets);
        QCOMPARE(none.window("fake.day")->resetsAt, std::int64_t(0));
        store.stored = {day};

        // A day later the first window is over; the next response starts another.
        Message second = first;
        second.ts = now + (24 * Hour) + Hour;
        store.responses = {first, second};
        const std::int64_t later = second.ts + (10LL * 60 * 1000);
        cache.fits.insert("fake.main.fake.day", {fit, later});
        const Report next = ReportService(provider, store, cache, names, FakeClock(later)).build(budgets);
        QCOMPARE(next.find("/p/a")->usage("fake.day").state(), QString("over"));
        QCOMPARE(next.window("fake.day")->resetsAt, second.ts + (24 * Hour));
        QVERIFY(alertFor(next));
    }

    void aModelFilterCountsOnlyTheModelsItNames() {
        FakeUsageStore store;
        FakeFitCache cache;
        FakeProvider provider;
        provider.declared.windows[1].modelFilter = "big";
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const std::int64_t now = 1'000'000'000'000;
        const FakeClock clock(now);
        for (const char *family : {"big", "small"}) {
            Message m;
            m.ts = now - Hour;
            m.project = "/p/a";
            m.session = std::string("s-") + family;
            m.family = family;
            m.model = family;
            m.tokens.output = 1000;
            store.responses.append(m);
        }
        Reading day;
        day.ts = now - Hour;
        day.window = "fake.day";
        day.percent = 10;
        day.resetsAt = now + Hour;
        day.source = "poll";
        day.provider = "fake";
        store.stored = {day};
        const Report r = ReportService(provider, store, cache, names, clock).build(Budgets());
        const ProjectUsage *a = r.find("/p/a");
        QVERIFY(a);
        QCOMPARE(a->usage("fake.day").tokens.output, std::int64_t(1000));
        QCOMPARE(a->usage("fake.week").tokens.output, std::int64_t(2000));
    }

    // A database written before providers existed: everything in it was Claude's.
    void aDatabaseFromBeforeProvidersMigratesToClaude() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("old.db");
        {
            QSqlDatabase old = QSqlDatabase::addDatabase("QSQLITE", "legacy");
            old.setDatabaseName(path);
            QVERIFY(old.open());
            QSqlQuery q(old);
            for (const char *sql : {
                     "CREATE TABLE files(path TEXT PRIMARY KEY, size INTEGER, offset INTEGER)",
                     "CREATE TABLE projects(key TEXT PRIMARY KEY, path TEXT NOT NULL)",
                     "CREATE TABLE messages(id TEXT PRIMARY KEY, ts INTEGER NOT NULL, project TEXT NOT NULL,"
                     " session TEXT, model TEXT, family TEXT, input INTEGER, output INTEGER, cw5m INTEGER,"
                     " cw1h INTEGER, cr INTEGER)",
                     "CREATE TABLE readings(ts INTEGER NOT NULL, source TEXT NOT NULL, window TEXT NOT NULL,"
                     " percent REAL NOT NULL, resets_at INTEGER, session TEXT, account TEXT,"
                     " PRIMARY KEY(ts, source, window))",
                     "CREATE TABLE notified(project TEXT, window TEXT, resets_at INTEGER, level INTEGER,"
                     " PRIMARY KEY(project, window, resets_at, level))",
                     "CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT)",
                     "CREATE TABLE session_accounts(session TEXT NOT NULL, account TEXT NOT NULL,"
                     " since INTEGER NOT NULL, PRIMARY KEY(session, account))",
                     "INSERT INTO files VALUES('/t/a', 10, 10)",
                     "INSERT INTO projects VALUES('-a', '/p/a')",
                     "INSERT INTO messages VALUES('m1', 100, '/p/a', 's1', 'opus', 'opus', 1, 2, 3, 4, 5)",
                     "INSERT INTO readings VALUES(200, 'statusline', 'weekly', 33, 900, 's1', 'main')",
                     "INSERT INTO notified VALUES('/p/a', 'weekly', 900, 1)",
                     "INSERT INTO session_accounts VALUES('s1', 'main', 50)",
                     "INSERT INTO meta VALUES('fit.main.weekly', 'stale')",
                     "INSERT INTO meta VALUES('other', 'kept')",
                     "PRAGMA user_version=2",
                 })
                QVERIFY2(q.exec(sql), sql);
        }
        QSqlDatabase::removeDatabase("legacy");

        SqliteStore store(path);
        QVERIFY2(store.ok(), qPrintable(store.error()));
        QCOMPARE(store.messages("claude", 0).size(), 1);
        QCOMPARE(store.messages("claude", 0).front().tokens.output, std::int64_t(2));
        QVERIFY(store.messages("other", 0).empty());
        QCOMPARE(store.projectTotals("claude").size(), 1);
        QCOMPARE(store.projectFolders("claude").at("-a"), std::string("/p/a"));
        QVERIFY(store.projectFolders("other").empty());
        QCOMPARE(store.offset("/t/a"), std::int64_t(10));
        ReadingQuery query;
        query.provider = "claude";
        query.window = "weekly";
        QCOMPARE(store.readings(query).size(), 1);
        QCOMPARE(store.readings(query).front().account, std::string("main"));
        query.provider = "other";
        QVERIFY(store.readings(query).empty());
        QCOMPARE(store.sessionAccounts("claude").size(), 1);
        QVERIFY(store.sessionAccounts("other").empty());
        QVERIFY(!store.firstTime({"/p/a", "weekly", 900, 1, "claude"}));  // already told
        QVERIFY(store.firstTime({"/p/a", "weekly", 900, 1, "other"}));
        // Fits were keyed without a provider: dropped, so they fit again.
        QCOMPARE(store.load("claude", "main", "weekly").at, std::int64_t(0));
        QSqlQuery q(store.db());
        q.exec("SELECT value FROM meta WHERE key = 'other'");
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QString("kept"));
        q.exec("PRAGMA user_version");
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 18);
        QVERIFY(q.exec("SELECT COUNT(*) FROM settings"));  // version 9 keeps the settings
    }

    // Fits and shares worked out while backdated readings stood are dropped
    // when the database is opened by a build that sets those readings aside,
    // so the correction shows at once; the readings themselves are kept.
    void openingAVersionThreeDatabaseDropsFitsAndSharesAndBumpsTheGeneration() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("v3.db");
        {
            SqliteStore store(path);
            QVERIFY(store.ok());
            Reading r;
            r.provider = "claude";
            r.ts = 5;
            r.source = "statusline";
            r.window = "weekly";
            r.percent = 62;
            QVERIFY(store.insertReading(r));
            QSqlQuery q(store.db());
            for (const char *sql : {"INSERT INTO meta VALUES('fit.claude.main.weekly', '{}')",
                                    "INSERT INTO meta VALUES('fit.claude.main.weekly.at', '99')",
                                    "INSERT INTO meta VALUES('share_generation.claude', '4')",
                                    "INSERT INTO meta VALUES('other', 'kept')"})
                QVERIFY2(q.exec(sql), sql);
            QVERIFY(q.exec("INSERT INTO share_windows VALUES('claude', 'main', 'weekly', 1)"));
            QVERIFY(q.exec("INSERT INTO shares VALUES('claude', 'main', 'weekly', '/p/a', 3)"));
            QVERIFY(q.exec("INSERT INTO shares VALUES('other', 'main', 'weekly', '/p/a', 3)"));  // no generation yet
            QVERIFY(q.exec("DROP INDEX messages_account_ts"));
            QVERIFY(q.exec("DROP INDEX messages_session_account"));
            QVERIFY(q.exec("ALTER TABLE messages DROP COLUMN account"));
            QVERIFY(q.exec("ALTER TABLE messages DROP COLUMN machine"));
            QVERIFY(q.exec("ALTER TABLE limits DROP COLUMN resets_at"));
            QVERIFY(q.exec("DROP INDEX messages_provisional"));
            QVERIFY(q.exec("ALTER TABLE messages DROP COLUMN provisional_folder"));
            QVERIFY(q.exec("PRAGMA user_version=3"));
        }
        SqliteStore store(path);
        QVERIFY2(store.ok(), qPrintable(store.error()));
        QCOMPARE(store.load("claude", "main", "weekly").at, std::int64_t(0));
        QSqlQuery meta(store.db());
        QVERIFY(meta.exec("SELECT value FROM meta WHERE key = 'share_generation.claude'"));
        QVERIFY(meta.next());
        QCOMPARE(meta.value(0).toString(), QString("5"));
        // A provider whose shares were never dropped had no generation: it has one now.
        QVERIFY(meta.exec("SELECT value FROM meta WHERE key = 'share_generation.other'"));
        QVERIFY(meta.next());
        QCOMPARE(meta.value(0).toString(), QString("1"));
        QVERIFY(store.loadShares("other", "main", "weekly").projects.empty());
        QVERIFY(meta.exec("SELECT value FROM meta WHERE key = 'other'"));
        QVERIFY(meta.next());
        QCOMPARE(meta.value(0).toString(), QString("kept"));
        QVERIFY(store.loadShares("claude", "main", "weekly").projects.empty());
        ReadingQuery query;
        query.provider = "claude";
        query.window = "weekly";
        QCOMPARE(store.readings(query).size(), 1);
        QSqlQuery q(store.db());
        QVERIFY(q.exec("PRAGMA user_version"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 18);
    }

    // Fits and shares worked out while a stray high reading hid the real ones
    // are dropped the same way.
    void openingAVersionFourDatabaseDropsFitsAndSharesAndBumpsTheGeneration() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("v4.db");
        {
            SqliteStore store(path);
            QVERIFY(store.ok());
            Reading r;
            r.provider = "claude";
            r.ts = 5;
            r.source = "statusline";
            r.window = "weekly";
            r.percent = 62;
            QVERIFY(store.insertReading(r));
            QSqlQuery q(store.db());
            for (const char *sql : {"INSERT INTO meta VALUES('fit.claude.main.weekly', '{}')",
                                    "INSERT INTO meta VALUES('fit.claude.main.weekly.at', '99')",
                                    "INSERT INTO meta VALUES('share_generation.claude', '4')",
                                    "INSERT INTO meta VALUES('other', 'kept')"})
                QVERIFY2(q.exec(sql), sql);
            QVERIFY(q.exec("INSERT INTO share_windows VALUES('claude', 'main', 'weekly', 1)"));
            QVERIFY(q.exec("INSERT INTO shares VALUES('claude', 'main', 'weekly', '/p/a', 3)"));
            QVERIFY(q.exec("INSERT INTO shares VALUES('other', 'main', 'weekly', '/p/a', 3)"));  // no generation yet
            QVERIFY(q.exec("DROP INDEX messages_account_ts"));
            QVERIFY(q.exec("DROP INDEX messages_session_account"));
            QVERIFY(q.exec("ALTER TABLE messages DROP COLUMN account"));
            QVERIFY(q.exec("ALTER TABLE messages DROP COLUMN machine"));
            QVERIFY(q.exec("ALTER TABLE limits DROP COLUMN resets_at"));
            QVERIFY(q.exec("DROP INDEX messages_provisional"));
            QVERIFY(q.exec("ALTER TABLE messages DROP COLUMN provisional_folder"));
            QVERIFY(q.exec("PRAGMA user_version=4"));
        }
        SqliteStore store(path);
        QVERIFY2(store.ok(), qPrintable(store.error()));
        QCOMPARE(store.load("claude", "main", "weekly").at, std::int64_t(0));
        QSqlQuery meta(store.db());
        QVERIFY(meta.exec("SELECT value FROM meta WHERE key = 'share_generation.claude'"));
        QVERIFY(meta.next());
        QCOMPARE(meta.value(0).toString(), QString("5"));
        // A provider whose shares were never dropped had no generation: it has one now.
        QVERIFY(meta.exec("SELECT value FROM meta WHERE key = 'share_generation.other'"));
        QVERIFY(meta.next());
        QCOMPARE(meta.value(0).toString(), QString("1"));
        QVERIFY(store.loadShares("other", "main", "weekly").projects.empty());
        QVERIFY(meta.exec("SELECT value FROM meta WHERE key = 'other'"));
        QVERIFY(meta.next());
        QCOMPARE(meta.value(0).toString(), QString("kept"));
        QVERIFY(store.loadShares("claude", "main", "weekly").projects.empty());
        ReadingQuery query;
        query.provider = "claude";
        query.window = "weekly";
        QCOMPARE(store.readings(query).size(), 1);
        QSqlQuery q(store.db());
        QVERIFY(q.exec("PRAGMA user_version"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 18);
    }

    // Fits and shares worked out while stale status lines outvoted the plan's record
    // are dropped the same way.
    void openingAVersionFiveDatabaseDropsFitsAndSharesAndBumpsTheGeneration() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("v5.db");
        {
            SqliteStore store(path);
            QVERIFY(store.ok());
            Reading r;
            r.provider = "claude";
            r.ts = 5;
            r.source = "statusline";
            r.window = "weekly";
            r.percent = 62;
            QVERIFY(store.insertReading(r));
            QSqlQuery q(store.db());
            for (const char *sql : {"INSERT INTO meta VALUES('fit.claude.main.weekly', '{}')",
                                    "INSERT INTO meta VALUES('fit.claude.main.weekly.at', '99')",
                                    "INSERT INTO meta VALUES('share_generation.claude', '4')",
                                    "INSERT INTO meta VALUES('other', 'kept')"})
                QVERIFY2(q.exec(sql), sql);
            QVERIFY(q.exec("INSERT INTO share_windows VALUES('claude', 'main', 'weekly', 1)"));
            QVERIFY(q.exec("INSERT INTO shares VALUES('claude', 'main', 'weekly', '/p/a', 3)"));
            QVERIFY(q.exec("INSERT INTO shares VALUES('other', 'main', 'weekly', '/p/a', 3)"));  // no generation yet
            QVERIFY(q.exec("DROP INDEX messages_account_ts"));
            QVERIFY(q.exec("DROP INDEX messages_session_account"));
            QVERIFY(q.exec("ALTER TABLE messages DROP COLUMN account"));
            QVERIFY(q.exec("ALTER TABLE messages DROP COLUMN machine"));
            QVERIFY(q.exec("ALTER TABLE limits DROP COLUMN resets_at"));
            QVERIFY(q.exec("DROP INDEX messages_provisional"));
            QVERIFY(q.exec("ALTER TABLE messages DROP COLUMN provisional_folder"));
            QVERIFY(q.exec("PRAGMA user_version=5"));
        }
        SqliteStore store(path);
        QVERIFY2(store.ok(), qPrintable(store.error()));
        QCOMPARE(store.load("claude", "main", "weekly").at, std::int64_t(0));
        QSqlQuery meta(store.db());
        QVERIFY(meta.exec("SELECT value FROM meta WHERE key = 'share_generation.claude'"));
        QVERIFY(meta.next());
        QCOMPARE(meta.value(0).toString(), QString("5"));
        // A provider whose shares were never dropped had no generation: it has one now.
        QVERIFY(meta.exec("SELECT value FROM meta WHERE key = 'share_generation.other'"));
        QVERIFY(meta.next());
        QCOMPARE(meta.value(0).toString(), QString("1"));
        QVERIFY(store.loadShares("other", "main", "weekly").projects.empty());
        QVERIFY(meta.exec("SELECT value FROM meta WHERE key = 'other'"));
        QVERIFY(meta.next());
        QCOMPARE(meta.value(0).toString(), QString("kept"));
        QVERIFY(store.loadShares("claude", "main", "weekly").projects.empty());
        ReadingQuery query;
        query.provider = "claude";
        query.window = "weekly";
        QCOMPARE(store.readings(query).size(), 1);
        QSqlQuery q(store.db());
        QVERIFY(q.exec("PRAGMA user_version"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 18);
    }

    void twoProvidersKeepTheirOwnUsageAndReadings() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SqliteStore store(dir.filePath("allot.db"));
        QVERIFY(store.ok());
        const auto providerList = QStringList{"claude", "other"};
        for (const QString &provider : providerList) {
            ScanBatch batch;
            batch.provider = toStd(provider);
            batch.path = toStd("/t/" + provider);
            Message m;
            m.id = "same-id";  // another provider may use the same ids
            m.ts = 100;
            m.project = "/p/a";
            m.tokens.output = provider == "claude" ? 1 : 20;
            batch.messages.push_back(m);
            batch.projects.push_back({"-a", toStd("/p/" + provider), "/p/a"});
            QCOMPARE(store.commit(batch), 1);
            Reading r;
            r.provider = toStd(provider);
            r.ts = 5;
            r.source = "poll";
            r.window = "w";
            r.percent = provider == "claude" ? 10 : 90;
            QVERIFY(store.insertReading(r));
        }
        QCOMPARE(store.messages("claude", 0).size(), 1);
        QCOMPARE(store.messages("claude", 0).front().tokens.output, std::int64_t(1));
        QCOMPARE(store.messages("other", 0).front().tokens.output, std::int64_t(20));
        // The same session and account under two providers are two records.
        store.recordSession({"s1", "main", 10, "claude"});
        store.recordSession({"s1", "main", 20, "other"});
        QCOMPARE(store.sessionAccounts("claude").size(), 1);
        QCOMPARE(store.sessionAccounts("other").front().since, std::int64_t(20));
        QCOMPARE(store.lastMessageAt("claude", "s1"), std::int64_t(0));
        Message later;
        later.id = "m2";
        later.ts = 900;
        later.project = "/p/a";
        later.session = "s1";
        later.tokens.output = 1;
        ScanBatch more;
        more.provider = "other";
        more.path = "/t/more";
        more.messages.push_back(later);
        QCOMPARE(store.commit(more), 1);
        QCOMPARE(store.lastMessageAt("other", "s1"), std::int64_t(900));
        QCOMPARE(store.lastMessageAt("claude", "s1"), std::int64_t(0));
        QCOMPARE(store.projectFolders("other").at("-a"), std::string("/p/other"));
        ReadingQuery query;
        query.window = "w";
        query.provider = "other";
        QCOMPARE(store.readings(query).front().percent, 90.0);
        CachedFit cached;
        cached.at = 7;
        store.save("claude", "main", "w", cached);
        QCOMPARE(store.load("claude", "main", "w").at, std::int64_t(7));
        QCOMPARE(store.load("other", "main", "w").at, std::int64_t(0));
    }

    // Fresh databases and migrated ones end with the same keys: a row belongs to a provider.
    void freshAndMigratedDatabasesKeyRowsByProvider() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto keys = [](SqliteStore &store, const QString &table) {
            QStringList columns;
            QSqlQuery q(store.db());
            q.exec("SELECT name FROM pragma_table_info('" + table + "') WHERE pk > 0 ORDER BY pk");
            while (q.next())
                columns << q.value(0).toString();
            return columns;
        };
        SqliteStore fresh(dir.filePath("fresh.db"));
        QVERIFY(fresh.ok());
        const QString path = dir.filePath("old.db");
        {
            QSqlDatabase old = QSqlDatabase::addDatabase("QSQLITE", "legacy2");
            old.setDatabaseName(path);
            QVERIFY(old.open());
            QSqlQuery q(old);
            for (const char *sql : {
                     "CREATE TABLE files(path TEXT PRIMARY KEY, size INTEGER, offset INTEGER)",
                     "CREATE TABLE projects(key TEXT PRIMARY KEY, path TEXT NOT NULL)",
                     "CREATE TABLE messages(id TEXT PRIMARY KEY, ts INTEGER NOT NULL, project TEXT NOT NULL,"
                     " session TEXT, model TEXT, family TEXT, input INTEGER, output INTEGER, cw5m INTEGER,"
                     " cw1h INTEGER, cr INTEGER)",
                     "CREATE TABLE readings(ts INTEGER NOT NULL, source TEXT NOT NULL, window TEXT NOT NULL,"
                     " percent REAL NOT NULL, resets_at INTEGER, session TEXT, account TEXT,"
                     " PRIMARY KEY(ts, source, window))",
                     "CREATE TABLE notified(project TEXT, window TEXT, resets_at INTEGER, level INTEGER,"
                     " PRIMARY KEY(project, window, resets_at, level))",
                     "CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT)",
                     "CREATE TABLE session_accounts(session TEXT NOT NULL, account TEXT NOT NULL,"
                     " since INTEGER NOT NULL, PRIMARY KEY(session, account))",
                     "PRAGMA user_version=2",
                 })
                QVERIFY2(q.exec(sql), sql);
        }
        QSqlDatabase::removeDatabase("legacy2");
        SqliteStore migrated(path);
        QVERIFY(migrated.ok());
        for (const char *table : {"messages", "readings", "session_accounts", "notified", "projects"}) {
            QVERIFY2(keys(fresh, table).value(0) == "provider", table);
            QCOMPARE(keys(migrated, table), keys(fresh, table));
        }
    }

    // Absent is not empty: a response that recorded no session, or an empty
    // one, reads back as exactly that, and a required field that is missing
    // fails the batch instead of being stored.
    void anOptionalFieldKeepsAbsentApartFromEmpty() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SqliteStore store(dir.filePath("allot.db"));
        QVERIFY(store.ok());
        Message empty;
        empty.id = "m1";
        empty.ts = 5;
        empty.project = "/p/a";
        empty.session = "";  // recorded, and empty
        empty.family = "any";
        Message absent = empty;
        absent.id = "m2";
        absent.ts = 6;
        absent.session = std::nullopt;  // not recorded
        absent.model = std::nullopt;
        empty.model = "";
        ScanBatch batch;
        batch.provider = "claude";
        batch.path = "/t/a";
        batch.messages = {empty, absent};
        QCOMPARE(store.commit(batch), 2);
        const std::vector<Message> back = store.messages("claude", 0);
        QCOMPARE(back.size(), 2);
        QVERIFY(back[0].session.has_value());
        QCOMPARE(back[0].session.value_or("x"), std::string());
        QVERIFY(back[0].model.has_value());
        QCOMPARE(back[0].model.value_or("x"), std::string());
        QVERIFY(!back[1].session.has_value());
        QVERIFY(!back[1].model.has_value());
        QCOMPARE(back[1].family.value_or(""), std::string("any"));
        // Required: no id, or no project, is refused whole.
        Message nameless = empty;
        nameless.id.clear();
        batch.messages = {nameless};
        batch.path = "/t/b";
        QVERIFY(store.commit(batch) < 0);
        nameless = empty;
        nameless.project.clear();
        batch.messages = {nameless};
        QVERIFY(store.commit(batch) < 0);
    }

    // A batch is stored whole or not at all, and a failed one leaves the file unread.
    void aBatchThatFailsToStoreLeavesTheOffset() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SqliteStore store(dir.filePath("allot.db"));
        QVERIFY(store.ok());
        Message good;
        good.id = "m1";
        good.ts = 5;
        good.project = "/p/a";
        Message bad = good;
        bad.id = "m2";
        bad.project = {};  // a response needs its project: this batch is refused
        ScanBatch batch;
        batch.provider = "claude";
        batch.path = "/t/a";
        batch.size = 100;
        batch.offset = 100;
        batch.messages = {good, bad};
        QVERIFY(store.commit(batch) < 0);
        QCOMPARE(store.offset("/t/a"), std::int64_t(0));
        QVERIFY(store.messages("claude", 0).empty());  // the good one was undone too

        batch.messages = {good};
        QCOMPARE(store.commit(batch), 1);
        QCOMPARE(store.offset("/t/a"), std::int64_t(100));

        // A reading that breaks a constraint other than "already there" fails the
        // batch; a duplicate is still fine.
        Reading nameless;
        nameless.provider = "claude";
        nameless.ts = 1;
        nameless.window = "weekly";  // no source
        batch.readings = {nameless};
        batch.path = "/t/c";
        QVERIFY(store.commit(batch) < 0);
        QCOMPARE(store.offset("/t/c"), std::int64_t(0));
        Reading twice = nameless;
        twice.source = "limit";
        batch.readings = {twice, twice};
        QCOMPARE(store.commit(batch), 1);
        QCOMPARE(store.offset("/t/c"), std::int64_t(100));
        batch.readings.clear();
        batch.offset = 100;

        // A reading that can't be written undoes the batch as well (the table
        // is gone, so the insert itself fails).
        Reading reading;
        reading.provider = "claude";
        reading.ts = 1;
        reading.window = "weekly";
        reading.source = "limit";
        batch.readings = {reading};
        batch.path = "/t/b";
        batch.offset = 7;
        QVERIFY(QSqlQuery(store.db()).exec("DROP TABLE readings"));
        QVERIFY(store.commit(batch) < 0);
        QCOMPARE(store.offset("/t/b"), std::int64_t(0));
    }

    // The scanner doesn't move its cursor past a batch the sink couldn't store.
    void aScannerStopsAtABatchTheSinkRefuses() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir().mkpath(dir.filePath("claude/projects/-a"));
        const QString file = dir.filePath("claude/projects/-a/s.jsonl");
        write(file, assistantLine("msg_a", "2026-11-27T10:00:00.000Z", 100, "/a"));
        Scanner scanner(toStd(dir.filePath("claude/projects")));
        UsageCursor cursor;
        const ScanResult refused = scanner.scanAll(cursor, [](const ScanBatch &) { return -1; });
        QVERIFY(refused.failed);
        QVERIFY(cursor.positions.empty());
        QVERIFY(cursor.projects.empty());  // what the refused batch learned is forgotten with it
        int linked = 0;
        const ScanResult taken = scanner.scanAll(cursor, [&linked](const ScanBatch &batch) {
            linked += static_cast<int>(batch.projects.size());
            return static_cast<int>(batch.messages.size());
        });
        QVERIFY(!taken.failed);
        QCOMPARE(linked, 1);  // the retry hands over the folder's project again
        QCOMPARE(taken.messages, 1);
    }

    // Saving the windows an editor shows keeps the shares it doesn't show.
    void changingSharesKeepsTheOtherWindowsShares() {
        FakeBudgetStore store;
        BudgetService service(store);
        QVERIFY(service.setBudget("/p/a", Budget::of({{"weekly", 25}, {"codex.weekly", 40}})).ok());
        const BudgetEdit edit = service.changeShares("/p/a", {{"weekly", 30}, {"session", 10}});
        QVERIFY(edit.ok());
        QVERIFY(edit.changed);
        Budgets loaded;
        QVERIFY(service.load(loaded).ok());
        QCOMPARE(loaded.get("/p/a").share("weekly"), 30.0);
        QCOMPARE(loaded.get("/p/a").share("session"), 10.0);
        QCOMPARE(loaded.get("/p/a").share("codex.weekly"), 40.0);
        QVERIFY(service.changeShares("/p/a", {{"weekly", -1}}).ok());
        QVERIFY(service.load(loaded).ok());
        QCOMPARE(loaded.get("/p/a").share("weekly"), -1.0);
        QCOMPARE(loaded.get("/p/a").share("codex.weekly"), 40.0);
    }

    // A provider that flags no window as primary gets its first one, everywhere.
    void theFirstWindowIsPrimaryWhenNoneIsFlagged() {
        FakeUsageStore store;
        FakeFitCache cache;
        FakeProvider provider;
        for (WindowSpec &w : provider.declared.windows)
            w.primary = false;
        provider.declared.windows[0].show = WindowSpec::Show::WhenUsed;  // not shown, unless it is the primary
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const std::int64_t now = 1'000'000'000'000;
        const FakeClock clock(now);
        Message m;
        m.ts = now - Hour;
        m.project = "/p/a";
        m.session = "s1";
        m.family = "any";
        m.model = "opus";
        m.tokens.output = 1000;
        store.responses = {m};
        const Report r = ReportService(provider, store, cache, names, clock).build(Budgets());
        QCOMPARE(r.primary().spec.id, QString("fake.week"));
        QVERIFY(r.window("fake.week")->spec.primary);
        QVERIFY(!r.window("fake.day")->spec.primary);
        QCOMPARE(r.shownWindows().front()->spec.id, std::string("fake.week"));
        QVERIFY(r.find("/p/a")->primaryByModel.count("opus") > 0);
        QVERIFY(r.find("/p/a")->lists(*r.window("fake.week")));
        const QJsonArray listed = reportJson(r).value("windows").toArray();
        QVERIFY(listed.first().toObject().value("primary").toBool());
    }

    // A budget set on an unbudgeted merge target is made from what governs it.
    void changingSharesStartsFromTheGoverningBudget() {
        FakeBudgetStore store;
        BudgetService service(store);
        QVERIFY(service.setBudget("/p/donor", Budget::of({{"weekly", 25}, {"codex.weekly", 40}})).ok());
        QVERIFY(service.merge("/p/donor", "/p/target").edit.ok());
        QVERIFY(service.changeShares("/p/target", {{"weekly", 30}}).ok());
        Budgets loaded;
        QVERIFY(service.load(loaded).ok());
        QCOMPARE(loaded.effective("/p/target").share("weekly"), 30.0);
        QCOMPARE(loaded.effective("/p/target").share("codex.weekly"), 40.0);
    }

    // The child runs this binary again with the variable set; see below.
    void anOutOfRangeAccessAborts() {
        if (qEnvironmentVariableIsSet("ALLOT_TEST_OVERRUN")) {
            forbidCore();  // the abort below is expected: no core dump
            QList<int> list{1, 2, 3};
            // volatile: the compiler may not fold the access away.
            const volatile qsizetype at = list.size() + 8;
            const int value = list[at];
            Q_UNUSED(value)
            return;  // Only reached when nothing checked the index.
        }
        QProcess child;
        child.setProcessEnvironment([] {
            auto env = QProcessEnvironment::systemEnvironment();
            env.insert("ALLOT_TEST_OVERRUN", "1");
            return env;
        }());
        child.setProcessChannelMode(QProcess::MergedChannels);
        child.start(QCoreApplication::applicationFilePath(), {"anOutOfRangeAccessAborts"});
        QVERIFY(child.waitForFinished(30000));
        QCOMPARE(child.exitStatus(), QProcess::CrashExit);
        // Qt prints "ASSERT: ..." before it aborts: an unrelated crash doesn't.
        QVERIFY2(child.readAll().contains("ASSERT"), "the child crashed without a Qt assertion");
    }

    void aDefaultBudgetCapsProjectsWithoutTheirOwn() {
        const PlanWorld w(40);  // /p/a is at 30 points, /p/b at 10
        Budgets budgets;
        budgets.set("/p/a", Budget::of({{"fake.week", 50}}));

        // Off while unset: /p/b has no budget, as before.
        Report r = w.reports.build(budgets);
        QCOMPARE(r.find("/p/b")->usage("fake.week").budget, -1.0);
        QCOMPARE(r.find("/p/b")->state(), QString("none"));

        budgets.setDefaultBudget(Budget::of({{"fake.week", 12}}));
        r = w.reports.build(budgets);
        const WindowUsage b = r.find("/p/b")->usage("fake.week");
        QCOMPARE(b.budget, 12.0);
        QVERIFY(b.budgetDefault);
        QCOMPARE(b.state(), QString("near"));  // 10 of 12
        // The window without a share follows the primary's, as a budget does.
        QCOMPARE(r.find("/p/b")->usage("fake.day").budget, 12.0);
        QCOMPARE(r.find("/p/b")->usage("fake.day").budgetFollows, QString("fake.week"));
        // A project's own budget is unaffected, and the default is no listing.
        const WindowUsage a = r.find("/p/a")->usage("fake.week");
        QCOMPARE(a.budget, 50.0);
        QVERIFY(!a.budgetDefault);
        QVERIFY(r.active(*r.find("/p/b")));  // it used the week
        QCOMPARE(reportJson(r)
                     .value("projects")
                     .toArray()
                     .first()
                     .toObject()
                     .value("fake.week")
                     .toObject()
                     .value("budgetKind")
                     .toString(),
                 QString("own"));

        // An explicit default share in the day window wins over following.
        budgets.setDefaultBudget(Budget::of({{"fake.week", 12}, {"fake.day", 5}}));
        r = w.reports.build(budgets);
        QCOMPARE(r.find("/p/b")->usage("fake.day").budget, 5.0);
        QCOMPARE(r.find("/p/b")->usage("fake.day").state(), QString("over"));

        // Merged projects are held by the budget that governs them, and a
        // default only where none does.
        QVERIFY(!budgets.merge("/p/b", "/p/a").has_value());
        r = w.reports.build(budgets);
        QVERIFY(!r.find("/p/a")->usage("fake.week").budgetDefault);
        budgets.unmerge("/p/b");
        budgets.clear("/p/a");
        QVERIFY(w.reports.build(budgets).find("/p/a")->usage("fake.week").budgetDefault);
    }

    void aFolderWithoutUsageIsHeldToTheDefaultBudget() {
        const PlanWorld w(40);
        Budgets budgets;
        budgets.setDefaultBudget(Budget::of({{"fake.week", 12}}));
        ReportRequest request;
        request.directories = {"/p/new", "/p/a/src"};
        const Report r = w.reports.build(budgets, request);
        const ProjectUsage *fresh = r.find("/p/new");
        QVERIFY(fresh);
        QCOMPARE(fresh->path, QString("/p/new"));
        QCOMPARE(fresh->usage("fake.week").percent, 0.0);
        QCOMPARE(fresh->usage("fake.week").budget, 12.0);
        QVERIFY(fresh->usage("fake.week").budgetDefault);
        // A folder inside a project allot knows is that project, not a new one.
        QCOMPARE(r.find("/p/a/src")->path, QString("/p/a"));
        QVERIFY(!r.active(*fresh));
        // Without the request it isn't listed.
        QVERIFY(!w.reports.build(budgets).find("/p/new"));
    }

    void theReserveBlocksEveryoneButItsUsersOnceReached_data() {
        QTest::addColumn<double>("plan");
        QTest::addColumn<QString>("state");  // of a project that isn't a reserve user
        QTest::newRow("far") << 60.0 << "none";
        QTest::newRow("near") << 87.0 << "near";
        QTest::newRow("at the line") << 90.0 << "over";
        QTest::newRow("past it") << 96.0 << "over";
    }

    void theReserveBlocksEveryoneButItsUsersOnceReached() {
        QFETCH(double, plan);    // NOLINT(misc-const-correctness): QFETCH declares it
        QFETCH(QString, state);  // NOLINT(misc-const-correctness): QFETCH declares it
        const PlanWorld w(plan);
        Budgets budgets;
        budgets.setReserve(Budget::of({{"fake.week", 10}}));
        budgets.setReserveUser("/p/b", true);
        const Report r = w.reports.build(budgets);
        const ProjectUsage *a = r.find("/p/a");
        const ProjectUsage *b = r.find("/p/b");
        QVERIFY(!a->reserveUser);
        QVERIFY(b->reserveUser);
        QCOMPARE(r.window("fake.week")->reserve, 10.0);
        QCOMPARE(a->usage("fake.week").state(), state);
        // A reserve user may go on into the reserve.
        QCOMPARE(b->usage("fake.week").state(), QString("none"));
        QVERIFY(b->usage("fake.week").reserve.empty());
        if (state == "over") {
            QCOMPARE(a->usage("fake.week").reserve, QString("reached"));
            QCOMPARE(a->remaining(), 0.0);
            QCOMPARE(r.window("fake.week")->reserveState(), QString("reached"));
        } else if (state == "near") {
            QCOMPARE(a->usage("fake.week").reserve, QString("near"));
            QCOMPARE(a->remaining(), 3.0);
        } else {
            QCOMPARE(r.window("fake.week")->reserveState(), QString("ok"));
        }
        // The reserve follows the primary window like a budget: the day
        // window reads the same here, so it is reached there too.
        QCOMPARE(r.window("fake.day")->reserveFollows, QString("fake.week"));
        QCOMPARE(a->usage("fake.day").state(), state);
    }

    void theReserveIsOffWhenUnsetAndOwnWindowsOverrideIt() {
        const PlanWorld w(95);
        Budgets budgets;
        Report r = w.reports.build(budgets);
        QCOMPARE(r.window("fake.week")->reserve, -1.0);
        QCOMPARE(r.window("fake.week")->reserveState(), QString("none"));
        QCOMPARE(r.find("/p/a")->state(), QString("none"));
        // The day window's own reserve (2%) is not reached at 95%.
        budgets.setReserve(Budget::of({{"fake.week", 10}, {"fake.day", 2}}));
        r = w.reports.build(budgets);
        QCOMPARE(r.window("fake.week")->reserveState(), QString("reached"));
        QCOMPARE(r.window("fake.day")->reserve, 2.0);
        QCOMPARE(r.window("fake.day")->reserveState(), QString("near"));  // the line is at 98
        QVERIFY(r.window("fake.day")->reserveFollows.empty());
    }

    void aMergedProjectIsAReserveUserLikeItsBudgetIsGoverned() {
        Budgets budgets;
        budgets.setReserveUser("/p/old", true);
        QVERIFY(budgets.isReserveUser("/p/old"));
        QVERIFY(!budgets.isReserveUser("/p/target"));
        // Merged into a target without the mark: the group is a reserve user.
        QVERIFY(!budgets.merge("/p/old", "/p/target").has_value());
        QVERIFY(budgets.isReserveUser("/p/target"));
        QVERIFY(budgets.isReserveUser("/p/old"));
        // The mark on the target holds the merged ones too.
        budgets.unmerge("/p/old");
        QVERIFY(!budgets.isReserveUser("/p/target"));
        budgets.setReserveUser("/p/target", true);
        QVERIFY(!budgets.merge("/p/other", "/p/target").has_value());
        QVERIFY(budgets.isReserveUser("/p/other"));
        // Taking the mark away from the group removes every mark that made it one.
        QVERIFY(!budgets.merge("/p/old", "/p/target").has_value());
        budgets.setReserveUser("/p/target", false);
        QVERIFY(!budgets.isReserveUser("/p/target"));
        QVERIFY(!budgets.isReserveUser("/p/old"));
        QVERIFY(budgets.reserveUsers().empty());

        // Through the service: refused on a merged project, like a budget.
        FakeBudgetStore store;
        BudgetService service(store);
        QVERIFY(service.merge("/p/a", "/p/b").edit.ok());
        QVERIFY(!service.setReserveUser("/p/a", true).ok());
        QVERIFY(service.setReserveUser("/p/b", true).ok());
        Budgets loaded;
        QVERIFY(service.load(loaded).ok());
        QVERIFY(loaded.isReserveUser("/p/a"));
        // Split out, /p/a is not one: the mark was the target's.
        QVERIFY(service.unmerge("/p/a").ok());
        QVERIFY(service.load(loaded).ok());
        QVERIFY(!loaded.isReserveUser("/p/a"));
        QVERIFY(loaded.isReserveUser("/p/b"));
    }

    void theDefaultBudgetAndReserveAreStoredAndUndone() {
        const QTemporaryDir dir;
        const QString path = dir.filePath("budgets.json");
        // A file from before them loads unchanged and writes back without them.
        write(path, R"({"projects":{"/p/a":{"weekly":20}},"names":{"/p/a":"app"}})");
        Budgets old;
        QVERIFY(loadBudgets(old, path));
        QVERIFY(!old.defaultBudget().isSet() && !old.reserve().isSet() && old.reserveUsers().empty());
        QCOMPARE(budgetsJson(old), (QJsonObject{{"projects", QJsonObject{{"/p/a", QJsonObject{{"weekly", 20}}}}},
                                                {"names", QJsonObject{{"/p/a", "app"}}}}));

        BudgetFile file(path);
        BudgetService service(file);
        BudgetHistory history(service);
        history.record(service.changeDefault({{"weekly", 5}}).before);
        history.record(service.changeReserve({{"weekly", 10}}).before);
        history.record(service.setReserveUser("/p/infra", true).before);
        Budgets b;
        QVERIFY(loadBudgets(b, path));
        QCOMPARE(b.defaultBudget().share("weekly"), 5.0);
        QCOMPARE(b.reserve().share("weekly"), 10.0);
        QCOMPARE(b.reserveUsers(), std::vector<std::string>{"/p/infra"});
        QCOMPARE(b.get("/p/a").share("weekly"), 20.0);

        // Changing one window keeps the others; clearing removes it whole.
        QVERIFY(service.changeDefault({{"session", 7}}).ok());
        QVERIFY(loadBudgets(b, path));
        QCOMPARE(b.defaultBudget().share("weekly"), 5.0);
        QCOMPARE(b.defaultBudget().share("session"), 7.0);
        QVERIFY(service.changeDefault({{"session", -1}}).ok());
        QVERIFY(service.clearDefault().changed);
        QVERIFY(!service.clearDefault().changed);
        QVERIFY(loadBudgets(b, path));
        QVERIFY(!b.defaultBudget().isSet());

        // Undo walks back through each, redo forward again.
        QVERIFY(history.undo().ok());  // the reserve user
        QVERIFY(loadBudgets(b, path));
        QVERIFY(b.reserveUsers().empty());
        QVERIFY(history.undo().ok());  // the reserve
        QVERIFY(history.undo().ok());  // the default
        QVERIFY(loadBudgets(b, path));
        QVERIFY(!b.reserve().isSet() && !b.defaultBudget().isSet());
        QCOMPARE(budgetsJson(b), budgetsJson(old));
        QVERIFY(history.redo().ok());
        QVERIFY(loadBudgets(b, path));
        QCOMPARE(b.defaultBudget().share("weekly"), 5.0);
        // The window sets both at once: one change, one undo step.
        BudgetHistory window(service);
        window.record(service.changeLimits({{"weekly", 8}}, {{"weekly", 20}}).before);
        QVERIFY(loadBudgets(b, path));
        QCOMPARE(b.defaultBudget().share("weekly"), 8.0);
        QCOMPARE(b.reserve().share("weekly"), 20.0);
        QVERIFY(window.undo().ok());
        QVERIFY(!window.canUndo());
        QVERIFY(loadBudgets(b, path));
        QCOMPARE(b.defaultBudget().share("weekly"), 5.0);
        QVERIFY(!b.reserve().isSet());  // as it was before: only the default came back with the redo
        // Out-of-range values in a hand-edited file are dropped.
        write(path, R"({"default":{"weekly":0,"session":150},"reserve":{"weekly":100,"session":12}})");
        QVERIFY(loadBudgets(b, path));
        QVERIFY(!b.defaultBudget().isSet());
        QCOMPARE(b.reserve().shares.size(), 1);
        QCOMPARE(b.reserve().share("session"), 12.0);
        // Whatever a reserve edit accepts survives a reload; 100 doesn't.
        write(path, R"({"reserve":{"weekly":99.999,"session":100}})");
        QVERIFY(loadBudgets(b, path));
        QCOMPARE(b.reserve().share("weekly"), 99.999);
        QVERIFY(b.reserve().shares.count("session") == 0);
    }

    void theReserveAlertsOncePerWindowAndLevel() {
        PlanWorld w(87);
        Budgets budgets;
        budgets.setReserve(Budget::of({{"fake.week", 10}}));
        FakeNotificationLog log;
        FakeNotifier notifier;
        NotificationService service(w.provider, w.reports, log, notifier);
        // Near the line: the week's alert, and the day window follows the week's reserve.
        QCOMPARE(service.notifyBudgets(budgets), 2);
        QVERIFY(notificationText(notifier.sent.first()).title.contains("about to be reached"));
        QVERIFY(!notifier.sent.first().critical());
        QCOMPARE(service.notifyBudgets(budgets), 0);
        // Reached: once more, urgent.
        w.setPlan(91);
        QCOMPARE(service.notifyBudgets(budgets), 2);
        QVERIFY(notificationText(notifier.sent.last()).title.contains("is reached"));
        QVERIFY(notifier.sent.last().critical());
        QCOMPARE(service.notifyBudgets(budgets), 0);
        // Nothing is said when no reserve is set, however full the plan.
        FakeNotifier quiet;
        FakeNotificationLog fresh;
        QCOMPARE(NotificationService(w.provider, w.reports, fresh, quiet).notifyBudgets(Budgets()), 0);

        // A default budget alerts like an own one, and says which it is.
        w.setPlan(40);
        Budgets capped;
        capped.setDefaultBudget(Budget::of({{"fake.week", 12}}));
        QVERIFY(service.notifyBudgets(capped) > 0);
        QVERIFY(notificationText(notifier.sent.last()).title.contains("default"));
    }

    void adviceNamesTheWindowThatBlocks() {
        const PlanWorld w(40);  // /p/a is at 30 points of the week and of the day
        Budgets budgets;
        budgets.set("/p/a", Budget::of({{"fake.week", 90}, {"fake.day", 5}}));
        const Report r = w.reports.build(budgets);
        const ProjectUsage *a = r.find("/p/a");
        const QString text = rulingSentence(*a, BudgetRules::judge(w.provider.info(), r, *a), true);
        QVERIFY(text.contains("allot budget set /p/a --fake.day N"));
        QVERIFY(!text.contains("--fake.week N"));
    }

    void rulingsNameTheRuleAndHowToChangeIt() {
        const PlanWorld w(92);
        Budgets budgets;
        budgets.set("/p/a", Budget::of({{"fake.week", 20}}));
        budgets.setDefaultBudget(Budget::of({{"fake.week", 5}}));
        budgets.setReserve(Budget::of({{"fake.week", 10}}));
        budgets.setReserveUser("/p/b", true);
        const Report r = w.reports.build(budgets);
        const ProviderInfo &info = w.provider.info();
        const ProjectUsage *a = r.find("/p/a");
        const QString own = rulingSentence(*a, BudgetRules::judge(info, r, *a), true);
        QVERIFY(own.contains("over its budget"));
        QVERIFY(own.contains("allot budget set /p/a --fake.week N"));
        QVERIFY(own.contains("reserve is reached"));
        QVERIFY(own.contains("allot reserve allow /p/a"));

        // A project the default budget holds, which isn't a reserve user.
        budgets.clear("/p/a");
        const Report d = w.reports.build(budgets);
        const QString dflt = rulingSentence(*d.find("/p/a"), BudgetRules::judge(info, d, *d.find("/p/a")), true);
        QVERIFY(dflt.contains("over the default budget"));
        QVERIFY(dflt.contains("allot budget default --fake.week N"));
        // A reserve user is held by the budget alone: 23 points of the plan is over 5 too.
        const ProjectUsage *b = d.find("/p/b");
        const std::vector<Ruling> forB = BudgetRules::judge(info, d, *b);
        for (const Ruling &ruling : forB)
            QVERIFY(ruling.rule != Ruling::Rule::Reserve);
        // Under the lines there is nothing to say.
        const PlanWorld calm(10);
        const Report c = calm.reports.build(Budgets());
        QVERIFY(BudgetRules::judge(info, c, *c.find("/p/a")).empty());
    }

    void aFirstPromptInANewFolderIsHeldToTheDefaultBudget() {
        FakeUsageStore store;
        FakeScanLedger ledger;
        FakeFitCache cache;
        FakeProvider provider;
        const FakeWorkspaces workspaces;
        FakeBudgetStore budgetStore;
        const FakeClock clock(10'000);
        const ProjectNames names(workspaces);
        const ReportService reports(provider, store, cache, names, clock);
        ReadingService readings(store, "fake");
        SyncService sync(provider, ledger, readings);
        BudgetService budgets(budgetStore);
        SessionService sessions(provider, {sync, readings, reports, budgets}, store, clock);
        SessionEvent event;
        event.session = "s1";
        event.directories = {"/p/new"};

        // Nothing is set: an unknown folder is still no project.
        std::optional<SessionView> view = sessions.promptSubmitted(event);
        QVERIFY(view.has_value() && !view->project.has_value());
        QVERIFY(budgets.changeDefault({{"fake.week", 5}}).ok());
        view = sessions.promptSubmitted(event);
        if (!view || !view->project)
            QFAIL("a folder with no usage is a project under the default budget");
        QCOMPARE(view->project->path, QString("/p/new"));
        QCOMPARE(view->project->usage("fake.week").budget, 5.0);
        // The reserve alone holds it too, as a project that isn't a reserve user.
        QVERIFY(budgets.clearDefault().ok());
        QVERIFY(budgets.changeReserve({{"fake.week", 10}}).ok());
        view = sessions.promptSubmitted(event);
        QVERIFY(view.has_value() && view->project.has_value());
    }

    // A week is a run of the primary window between two resets: the moment of
    // a reset starts the next one, and the length never changes, so the
    // reset's hour is the same in UTC all year even where the clock moves.
    void weeksFollowTheResetSchedule() {
        const QTimeZone zone("Europe/Copenhagen");
        // Tuesday 2026-10-20 22:00 local (summer time), a reset; the clocks go
        // back on Sunday 2026-10-25.
        const std::int64_t reset = QDateTime(QDate(2026, 10, 20), QTime(22, 0), zone).toMSecsSinceEpoch();
        if (!zone.isValid()
            || zone.offsetFromUtc(QDateTime::fromMSecsSinceEpoch(reset, zone))
                   == zone.offsetFromUtc(QDateTime::fromMSecsSinceEpoch(reset + Week, zone)))
            QSKIP("this system's time zone data has no clock change in that week");
        const Weeks::Span first = Weeks::holding(reset, Week, reset + (3 * Hour));
        QCOMPARE(first.start, reset);
        QCOMPARE(first.end, reset + Week);
        // Just before a reset still belongs to the week it closes; the reset itself opens the next.
        QCOMPARE(Weeks::holding(reset, Week, reset + Week - 1).end, reset + Week);
        QCOMPARE(Weeks::holding(reset, Week, reset + Week).start, reset + Week);
        QCOMPARE(Weeks::holding(reset, Week, reset - 1).end, reset);
        // The schedule runs back as well as forward.
        QCOMPARE(Weeks::holding(reset, Week, reset - (240 * Hour)).end, reset - Week);
        QCOMPARE(Weeks::shifted(first, Week, -2).start, reset - (2 * Week));
        // After daylight time ends the reset is an hour earlier on the clock, not in UTC.
        const QDateTime next = QDateTime::fromMSecsSinceEpoch(first.end, zone);
        QCOMPARE(next.time(), QTime(21, 0));
        QCOMPARE(QDateTime::fromMSecsSinceEpoch(first.end, QTimeZone::UTC).time(),
                 QDateTime::fromMSecsSinceEpoch(first.start, QTimeZone::UTC).time());
    }

    void aDateNamesTheWeekHoldingItsNoon() {
        // Fixed offsets, so the test doesn't depend on a zone database.
        const SystemZone mountain{QTimeZone(QByteArray("UTC-07:00"))};
        const SystemZone tokyo{QTimeZone(QByteArray("UTC+09:00"))};
        const CivilDate date{2026, 11, 3};
        // The same date is a different moment in each zone, so a different week can hold it.
        QCOMPARE(mountain.noon(date), QDateTime(QDate(2026, 11, 3), QTime(19, 0), QTimeZone::UTC).toMSecsSinceEpoch());
        QCOMPARE(tokyo.noon(date), QDateTime(QDate(2026, 11, 3), QTime(3, 0), QTimeZone::UTC).toMSecsSinceEpoch());
        // A reset at Tuesday 22:00 in UTC-7 (05:00 UTC Wednesday) leaves Tuesday's noon in the week before it.
        const std::int64_t reset = QDateTime(QDate(2026, 11, 4), QTime(5, 0), QTimeZone::UTC).toMSecsSinceEpoch();
        QCOMPARE(Weeks::holding(reset, Week, mountain.noon(date)).end, reset);
        QCOMPARE(Weeks::holding(reset, Week, mountain.noon({2026, 11, 4})).start, reset);

        QCOMPARE(Weeks::parse("-1", mountain).value_or(WeekRequest{99, 0}).offset, -1);
        const auto now = Weeks::parse("0", mountain);
        QVERIFY(now.has_value() && now->current());
        QVERIFY(!Weeks::parse("1", mountain));
        QVERIFY(!Weeks::parse("last", mountain));
        QVERIFY(!Weeks::parse("2026-13-40", mountain));
        QCOMPARE(Weeks::parse("2026-11-03", mountain).value_or(WeekRequest{}).at, mountain.noon(date));
    }

    void weekTextIsParsedAsQtParsedIt_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("valid");
        QTest::addColumn<int>("offset");
        QTest::addColumn<QString>("date");  // yyyy-MM-dd, when the text names a date
        QTest::newRow("this week") << "0" << true << 0 << "";
        QTest::newRow("signed zero") << "-0" << true << 0 << "";
        QTest::newRow("plus zero") << "+0" << true << 0 << "";
        QTest::newRow("padded step") << " -2 " << true << -2 << "";
        QTest::newRow("tab padded") << "\t-1\n" << true << -1 << "";
        QTest::newRow("int minimum") << "-2147483648" << true << std::numeric_limits<int>::min() << "";
        QTest::newRow("forward") << "+1" << false << 0 << "";
        QTest::newRow("padded forward") << " 2" << false << 0 << "";
        QTest::newRow("past int") << "2147483648" << false << 0 << "";
        QTest::newRow("far past int") << "99999999999" << false << 0 << "";
        QTest::newRow("empty") << "" << false << 0 << "";
        QTest::newRow("sign only") << "-" << false << 0 << "";
        QTest::newRow("exponent") << "1e2" << false << 0 << "";
        QTest::newRow("hex") << "0x10" << false << 0 << "";
        QTest::newRow("fullwidth digits") << QString::fromUtf8("\xef\xbc\x90\xef\xbc\x90") << false << 0 << "";
        QTest::newRow("no-break space") << QString::fromUtf8("\xc2\xa0-1") << false << 0 << "";
        QTest::newRow("date") << "2026-11-03" << true << 0 << "2026-11-03";
        QTest::newRow("trailing space") << "2026-11-03 " << true << 0 << "2026-11-03";
        QTest::newRow("with time") << "2026-11-03T10:00" << true << 0 << "2026-11-03";
        QTest::newRow("other separators") << "2026/11/03" << true << 0 << "2026-11-03";
        QTest::newRow("dots") << "2026.11.03" << true << 0 << "2026-11-03";
        QTest::newRow("letter after") << "2026-11-03x" << true << 0 << "2026-11-03";
        QTest::newRow("first day") << "0001-01-01" << true << 0 << "0001-01-01";
        QTest::newRow("last day") << "9999-12-31" << true << 0 << "9999-12-31";
        QTest::newRow("leap day") << "2028-02-29" << true << 0 << "2028-02-29";
        QTest::newRow("century leap day") << "2000-02-29" << true << 0 << "2000-02-29";
        QTest::newRow("not a leap day") << "2026-02-29" << false << 0 << "";
        QTest::newRow("century not leap") << "1900-02-29" << false << 0 << "";
        QTest::newRow("day 30 of February") << "2026-02-30" << false << 0 << "";
        QTest::newRow("day 31 of April") << "2026-04-31" << false << 0 << "";
        QTest::newRow("month 13") << "2026-13-01" << false << 0 << "";
        QTest::newRow("day 0") << "2026-11-00" << false << 0 << "";
        QTest::newRow("month 0") << "2026-00-10" << false << 0 << "";
        QTest::newRow("year 0") << "0000-01-01" << false << 0 << "";
        QTest::newRow("short parts") << "2026-1-3" << false << 0 << "";
        QTest::newRow("no separators") << "20261103" << false << 0 << "";
        QTest::newRow("leading space") << " 2026-11-03" << false << 0 << "";
        QTest::newRow("signed year") << "+2026-11-03" << false << 0 << "";
        QTest::newRow("symbol separator") << "2026+11+03" << false << 0 << "";
        QTest::newRow("signed month") << "2026-+1-03" << false << 0 << "";
        QTest::newRow("digit after") << "2026-11-033" << false << 0 << "";
    }

    // The text rules were Qt's (QString::toInt, QDate::fromString); this holds the
    // standard-library version to the same answers.
    void weekTextIsParsedAsQtParsedIt() {
        QFETCH(QString, text);  // NOLINT(misc-const-correctness): QFETCH declares it
        QFETCH(bool, valid);    // NOLINT(misc-const-correctness): QFETCH declares it
        QFETCH(int, offset);    // NOLINT(misc-const-correctness): QFETCH declares it
        QFETCH(QString, date);  // NOLINT(misc-const-correctness): QFETCH declares it
        const SystemZone utc{QTimeZone::UTC};
        const auto request = Weeks::parse(text.toStdString(), utc);
        QCOMPARE(request.has_value(), valid);
        if (!valid)
            return;
        const WeekRequest got = request.value_or(WeekRequest{99, 99});
        QCOMPARE(got.offset, offset);
        if (date.isEmpty()) {
            QCOMPARE(got.at, 0);
            return;
        }
        const QDate d = QDate::fromString(date, Qt::ISODate);
        QCOMPARE(got.at, QDateTime(d, QTime(12, 0), QTimeZone::UTC).toMSecsSinceEpoch());
    }

    // The zone's own rules decide where a date's noon is: a day with a clock
    // change, and a zone whose standard time itself changed. The tz database
    // on the machine is the oracle, so the test reads the rule rather than
    // assuming it.
    void noonFollowsTheZoneDatabase_data() {
        QTest::addColumn<QByteArray>("zone");
        QTest::addColumn<int>("year");
        QTest::addColumn<int>("month");
        QTest::addColumn<int>("day");
        QTest::addColumn<QString>("utc");  // the expected moment, ISO in UTC
        // Spring forward 2026-03-08 in Alberta: the day before is MST (UTC-7), the day itself MDT (UTC-6).
        QTest::newRow("Edmonton before spring forward")
            << QByteArray("America/Edmonton") << 2026 << 3 << 7 << "2026-03-07T19:00:00Z";
        QTest::newRow("Edmonton spring forward day")
            << QByteArray("America/Edmonton") << 2026 << 3 << 8 << "2026-03-08T18:00:00Z";
        // 2026-11-01: Edmonton's offset rule changes. Clocks go back to UTC-6 and stay (tz 2026 data), so noon on
        // the day before (MDT, UTC-6) and on the day itself (CST, UTC-6) are both 18:00 UTC.
        QTest::newRow("Edmonton last day of daylight time")
            << QByteArray("America/Edmonton") << 2026 << 10 << 31 << "2026-10-31T18:00:00Z";
        QTest::newRow("Edmonton day the rule changes")
            << QByteArray("America/Edmonton") << 2026 << 11 << 1 << "2026-11-01T18:00:00Z";
        // Winter noon is UTC-6 (new rule) rather than the UTC-7 of 2025.
        QTest::newRow("Edmonton winter 2026")
            << QByteArray("America/Edmonton") << 2026 << 12 << 15 << "2026-12-15T18:00:00Z";
        QTest::newRow("Edmonton winter 2025")
            << QByteArray("America/Edmonton") << 2025 << 12 << 15 << "2025-12-15T19:00:00Z";
        // Europe: fall back 2026-10-25 (CEST to CET).
        QTest::newRow("Berlin before fall back")
            << QByteArray("Europe/Berlin") << 2026 << 10 << 24 << "2026-10-24T10:00:00Z";
        QTest::newRow("Berlin fall back day")
            << QByteArray("Europe/Berlin") << 2026 << 10 << 25 << "2026-10-25T11:00:00Z";
    }

    void noonFollowsTheZoneDatabase() {
        QFETCH(QByteArray, zone);  // NOLINT(misc-const-correctness): QFETCH declares it
        QFETCH(int, year);         // NOLINT(misc-const-correctness): QFETCH declares it
        QFETCH(int, month);        // NOLINT(misc-const-correctness): QFETCH declares it
        QFETCH(int, day);          // NOLINT(misc-const-correctness): QFETCH declares it
        QFETCH(QString, utc);      // NOLINT(misc-const-correctness): QFETCH declares it
        const QTimeZone tz(zone);
        if (!tz.isValid())
            QSKIP("the tz database has no such zone");
        // Older tz data has Edmonton going back to UTC-7 for the winter of 2026.
        const bool newRule =
            tz.offsetFromUtc(QDateTime(QDate(2026, 12, 15), QTime(12, 0), QTimeZone::UTC)) == -6 * 3600;
        if (zone == "America/Edmonton" && year == 2026 && month >= 11 && !newRule)
            QSKIP("this tz database predates Alberta's 2026 change");
        const SystemZone system{tz};
        QCOMPARE(system.noon({year, month, day}), QDateTime::fromString(utc, Qt::ISODate).toMSecsSinceEpoch());
        // And through the week rules: the date names the week holding that noon.
        const QString text =
            QStringLiteral("%1-%2-%3").arg(year).arg(month, 2, 10, QLatin1Char('0')).arg(day, 2, 10, QLatin1Char('0'));
        QCOMPARE(Weeks::parse(text.toStdString(), system).value_or(WeekRequest{}).at, system.noon({year, month, day}));
    }

    // A week with readings: the plan's level at its end is shared out among the
    // projects, and the token totals are exactly what the store holds for it.
    void aPastWeekWithReadingsHasCalibratedShares() {
        FakeUsageStore store;
        const FakeProvider provider;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const std::int64_t now = 1'000'000'000'000;
        const std::int64_t reset = now + (48 * Hour);  // closes the current week
        const std::int64_t end = reset - Week;         // closes last week
        const FakeClock clock(now);
        const auto response = [&](std::int64_t ts, const QString &project, std::int64_t output) {
            Message m;
            m.ts = ts;
            m.project = toStd(project);
            m.session = "s1";
            m.family = "any";
            m.model = "m1";
            m.tokens.output = output;
            return m;
        };
        store.responses = {response(end - Week - 1, "/p/a", 5),  // the week before
                           response(end - Week, "/p/a", 700),    // a reset starts its week
                           response(end - Hour, "/p/b", 300),    //
                           response(end, "/p/a", 9000)};         // the next reset belongs to the next week
        const auto reading = [&](std::int64_t ts, double percent) {
            Reading r;
            r.ts = ts;
            r.window = "fake.week";
            r.percent = percent;
            r.resetsAt = end;
            r.source = "poll";
            r.account = "main";
            r.provider = "fake";
            return r;
        };
        Reading current = reading(now - Hour, 10);
        current.resetsAt = reset;
        store.stored = {reading(end - (3 * Hour), 25), reading(end - Hour, 40), reading(end - (2 * Hour), 30), current};

        const WeekService weeks(provider, store, names, clock);
        const WeekReport r = weeks.build(Budgets(), {"main", {-1, 0}});
        QVERIFY(r.ok());
        QCOMPARE(r.offset, -1);
        QCOMPARE(r.start, end - Week);
        QCOMPARE(r.end, end);
        QVERIFY(r.hasEarlier);
        QVERIFY(r.known);
        QCOMPARE(r.percent, 40.0);  // the highest reading of that week, not the current week's
        QCOMPARE(r.tokens.output, std::int64_t(1000));
        QCOMPARE(r.projects.size(), 2);
        QCOMPARE(r.projects[0].path, QString("/p/a"));
        QCOMPARE(r.projects[0].tokens.output, std::int64_t(700));
        QCOMPARE(r.projects[0].byModel.at("m1").output, std::int64_t(700));
        QVERIFY(qAbs(r.projects[0].percent - 28.0) < 1e-6);
        QVERIFY(qAbs(r.projects[1].percent - 12.0) < 1e-6);
        QVERIFY(qAbs(r.projects[0].tokenShare - 70.0) < 1e-6);
        QCOMPARE(weekReportJson(r).value("known").toBool(), true);
        QCOMPARE(weekReportJson(r)
                     .value("projects")
                     .toArray()
                     .first()
                     .toObject()
                     .value("tokens")
                     .toObject()
                     .value("total")
                     .toInteger(),
                 std::int64_t(700));

        // A reading with no local usage in its week is all elsewhere.
        store.responses = {};
        const WeekReport away = weeks.build(Budgets(), {"main", {-1, 0}});
        QVERIFY(away.ok() && away.known && away.projects.empty());
        QCOMPARE(away.local, 0.0);
        QCOMPARE(away.elsewhere, 40.0);
        store.responses = {response(end - Week, "/p/a", 700), response(end - Hour, "/p/b", 300)};

        // The week named by a moment in it is the same one; a moment on its closing reset is the next.
        QCOMPARE(weeks.build(Budgets(), {"main", {0, end - Hour}}).start, end - Week);
        QCOMPARE(weeks.build(Budgets(), {"main", {0, end}}).start, end);
    }

    // A week the plan read nothing in has no percentage to claim: projects
    // show their share of the week's tokens, and the report says so.
    void aPastWeekWithoutReadingsSharesTokens() {
        FakeUsageStore store;
        const FakeProvider provider;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const std::int64_t now = 1'000'000'000'000;
        const std::int64_t reset = now + (48 * Hour);
        const FakeClock clock(now);
        Reading current;
        current.ts = now - Hour;
        current.window = "fake.week";
        current.percent = 10;
        current.resetsAt = reset;
        current.source = "poll";
        current.account = "main";
        current.provider = "fake";
        store.stored = {current};
        Message a;
        a.ts = reset - (3 * Week) + Hour;
        a.project = "/p/a";
        a.session = "s1";
        a.family = "any";
        a.model = "m1";
        a.tokens.output = 750;
        Message b = a;
        b.project = "/p/b";
        b.tokens.output = 250;
        store.responses = {a, b};

        const WeekService weeks(provider, store, names, clock);
        const WeekReport r = weeks.build(Budgets(), {"main", {-2, 0}});
        QVERIFY(r.ok());
        QVERIFY(!r.known);
        QCOMPARE(r.percent, -1.0);
        QVERIFY(!r.hasEarlier);
        QCOMPARE(r.projects.size(), 2);
        QCOMPARE(r.projects[0].percent, -1.0);
        QCOMPARE(r.projects[0].tokenShare, 75.0);
        QCOMPARE(r.projects[1].tokenShare, 25.0);
        const QJsonObject json = weekReportJson(r);
        QVERIFY(json.value("percent").isNull());
        QVERIFY(json.value("note").toString().contains("isn't known"));

        // Nothing was used the week before: an empty week, not an error.
        const WeekReport empty = weeks.build(Budgets(), {"main", {-3, 0}});
        QVERIFY(empty.ok() && empty.projects.empty());
        // And a week that hasn't happened has no report.
        QVERIFY(!weeks.build(Budgets(), {"main", {0, reset + Hour}}).ok());
    }

    void aSetupStatusSpeaksInParts() {
        SetupStatus status;
        status.parts.push_back({"tools", "Tools", "on", true, false, {}});
        status.parts.push_back({"bar", "Bar", "another: x", false, true, "x"});
        QVERIFY(!status.connected());
        const QJsonObject json = setupStatusJson(status);
        QCOMPARE(json.value("tools").toBool(), true);
        QCOMPARE(json.value("otherBar").toString(), QString("x"));
        QVERIFY(!json.contains("otherTools"));
        status.parts[1].done = true;
        QVERIFY(status.connected());
    }

    // The preconditions the core states with ALLOT_EXPECT and a caller can
    // break from outside a function: each aborts, naming the condition. The
    // data a function is given from outside (readings, transcripts, budgets
    // read from a file) never reaches one of these.
    static void expectAbort(const Death &death, const char *condition) {
        QVERIFY2(death.aborted, condition);
        QVERIFY2(death.err.find("assertion failed: ") != std::string::npos, death.err.c_str());
        QVERIFY2(death.err.find(condition) != std::string::npos, death.err.c_str());
    }

    void addingATallyToItselfAborts() {
        Tokens tally;
        tally.input = 5;
        Tokens &same = tally;
        expectAbort(runForDeath([&] { tally += same; }), "this != &other");
        Tokens other;
        other.input = 2;
        tally += other;
        QCOMPARE(tally.input, 7);
    }

    void aFamilyScaledByAPriceNeedsAPrice() {
        Fit fit;
        fit.perUnit["opus"] = 2;
        Prices unpriced;
        unpriced.fallback = 0;
        expectAbort(runForDeath([&] { static_cast<void>(fit.percentFor("sonnet", 10, unpriced)); }),
                    "prices.fallback > 0");
        Prices priced;
        priced.fallback = 1;
        QCOMPARE(fit.percentFor("sonnet", 10, priced), 20.0);
    }

    void aCalibrationNeedsAWindowWithALength() {
        WindowSpec empty;
        empty.id = "weekly";
        expectAbort(runForDeath([&] { static_cast<void>(Calibration::credible({}, 0)); }), "windowLength > 0");
        expectAbort(runForDeath([&] { static_cast<void>(Calibration::steps({}, 1.0, 0)); }), "windowLength > 0");
        expectAbort(runForDeath([&] { static_cast<void>(Calibration::fit(empty, Prices{}, {}, {}, 1.0)); }),
                    "window.length > 0");
        expectAbort(
            runForDeath([&] { static_cast<void>(Calibration::crossValidate(empty, Prices{}, {}, {}, {1.0, 1.0})); }),
            "window.length > 0");
    }

    // A priority or verdict outside its declared values has no name.
    void anUndeclaredPriorityOrVerdictAborts() {
        // Parsed at run time, so the analyzer doesn't refuse a cast it can see
        // is out of range.
        const auto raw = static_cast<std::uint8_t>(std::strtoul("9", nullptr, 10));
        const auto priority = static_cast<Priority>(raw);
        const auto verdict = static_cast<BudgetVerdict>(raw);
        expectAbort(runForDeath([&] { static_cast<void>(priorityName(priority)); }), "found != PriorityNames.cend()");
        expectAbort(runForDeath([&] { static_cast<void>(verdictName(verdict)); }), "found != VerdictNames.cend()");
    }

    // A window without an id can't be decided on, for a project or without one.
    void aDispatchWindowNeedsAnId() {
        Report report = dispatchReport(1'800'000'000'000);
        report.windows[0].spec.id.clear();
        ProjectUsage shop;
        shop.path = "shop";
        expectAbort(runForDeath([&] { static_cast<void>(decideDispatch(report, &shop, {Priority::Low, "", true})); }),
                    "!window.empty()");
        expectAbort(runForDeath([&] { static_cast<void>(decideDispatch(report, nullptr, {Priority::Low, "", true})); }),
                    "!window.spec.id.empty()");
    }

    void aLeastSquaresProblemNeedsATargetForEveryRow() {
        expectAbort(runForDeath([] { static_cast<void>(Calibration::nnls({{1}, {1}}, {1})); }), "a.size() == y.size()");
        expectAbort(runForDeath([] { static_cast<void>(Calibration::nnls({{1, 0}, {1}}, {1, 2})); }),
                    "row.size() == n");
    }

    // The cost between two times is read from running totals searched by
    // time, so the samples are ordered before that: the same history in a
    // different order must give the same fit.
    void calibrationSamplesNeedNoParticularOrder() {
        std::vector<Sample> samples;
        std::vector<Reading> readings;
        samples.reserve(40);
        readings.reserve(20);
        double percent = 0;
        const std::int64_t reset = 200 * Hour;
        std::int64_t t = reset - (7LL * 24 * Hour);
        for (int step = 0; step < 20; ++step) {
            const double opus = 300000 + (50000.0 * (step % 4));
            const double sonnet = 200000 + (90000.0 * (step % 3));
            samples.push_back({t + (Hour / 4), "opus", opus});
            samples.push_back({t + (Hour / 2), "sonnet", sonnet});
            percent += (2e-6 * opus) + (1.2e-6 * sonnet);
            t += Hour;
            readings.push_back(reading(t, "weekly", percent, reset, "statusline"));
        }
        const WindowSpec window = claudeWindow("weekly");
        const Fit ordered = Calibration::fit(window, Claude.prices, readings, samples, 0.5);
        QVERIFY(ordered.calibrated);
        QVERIFY(qAbs(ordered.perUnit.at("opus") - 2e-6) < 2e-8);
        const std::vector<Sample> backwards(samples.rbegin(), samples.rend());
        std::vector<Sample> shuffled(samples);
        for (std::size_t i = 0; i + 1 < shuffled.size(); i += 2)
            std::swap(shuffled[i], shuffled[shuffled.size() - 1 - i]);
        for (const std::vector<Sample> &other : {backwards, shuffled}) {
            const Fit fit = Calibration::fit(window, Claude.prices, readings, other, 0.5);
            QCOMPARE(fit.perUnit, ordered.perUnit);
            QCOMPARE(fit.intervals, ordered.intervals);
            QCOMPARE(fit.calibrated, ordered.calibrated);
        }
    }

    void aProviderWindowWithoutALengthStopsTheAttributionAndTheReports() {
        FakeUsageStore store;
        FakeFitCache cache;
        FakeProvider provider;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const FakeClock clock(1'000'000'000'000);
        Message m;
        m.ts = 1'000'000'000'000 - Hour;
        m.project = "/p/a";
        m.session = "s1";
        m.tokens.output = 10;
        store.responses = {m};
        provider.declared.windows[1].length = 0;  // the day window
        expectAbort(
            runForDeath([&] { static_cast<void>(ReportService(provider, store, cache, names, clock).build({})); }),
            "window.length > 0");
        provider.declared.windows[0].length = 0;  // the primary one: the attribution divides by it
        expectAbort(runForDeath([&] {
                        static_cast<void>(Attribution(provider.declared, store, provider.plan(), provider.accounts()));
                    }),
                    "m_length > 0");
        expectAbort(runForDeath([&] {
                        static_cast<void>(
                            WeekService(provider, store, names, clock).build(Budgets(), {"main", {0, 0}}));
                    }),
                    "window.length > 0");
    }

    // Rows and project totals are two reads; a project that exists in one and
    // not yet in the other (a rename committed in between) is still listed
    // under its own path.
    void aProjectSeenOnlyInTheRowsIsListedUnderItsPath() {
        struct TotalsBehindTheRows : FakeUsageStore {
            [[nodiscard]] std::vector<ProjectTotal> projectTotals(const std::string & /*provider*/) const override {
                return {};
            }
        };
        TotalsBehindTheRows store;
        FakeFitCache cache;
        const FakeProvider provider;
        const FakeWorkspaces workspaces;
        const ProjectNames names(workspaces);
        const std::int64_t now = 1'000'000'000'000;
        const FakeClock clock(now);
        Message m;
        m.ts = now - Hour;
        m.project = "/p/renamed";
        m.session = "s1";
        m.family = "any";
        m.tokens.output = 1000;
        store.responses = {m};
        Budgets budgets;
        budgets.setName("/p/renamed", "storefront");
        budgets.setReserveUser("/p/renamed", true);
        const Report report = ReportService(provider, store, cache, names, clock).build(budgets);
        QCOMPARE(report.projects.size(), 1);
        QCOMPARE(report.projects[0].path, std::string("/p/renamed"));
        QCOMPARE(report.projects[0].name, std::string("storefront"));
        QVERIFY(report.projects[0].renamed);
        QVERIFY(report.projects[0].reserveUser);
    }

    void setupTextNamesExactlyTheProvidersParts() {
        FakeProvider fake;
        fake.setup.current = {{{"tools", "Tools", "on", true, false, {}},
                               {"hook", "Budget hook", "installed", true, false, {}},
                               {"statusLine", "Status line", "none", false, true, {}}}};
        const SetupStatus status = fake.integration().status();
        QCOMPARE(setuptext::partList(status, true), QLocale().createSeparatedList({"tools", "budget hook"}));
        QCOMPARE(setuptext::partList(status, false), QString("status line"));
        QCOMPARE(setuptext::allParts(status), QLocale().createSeparatedList({"tools", "budget hook", "status line"}));
        QVERIFY(fake.integration().connect({"allot", false}).ok());
        const QString now = setuptext::partList(fake.integration().status(), true);
        QCOMPARE(now, QString("tools"));
        QVERIFY(!now.contains("status line"));
    }

    void aReadingServiceStampsAProviderOnWhatItStores() {
        FakeUsageStore store;
        expectAbort(runForDeath([&] { static_cast<void>(ReadingService(store, "").record({})); }),
                    "!m_provider.empty()");
        QCOMPARE(ReadingService(store, "fake").record({}), 0);
    }

    void anExpectationThatHoldsDoesNothing() {
        const int items = 3;
        ALLOT_EXPECT(items == 3);
        const Death death = runForDeath([&] { ALLOT_EXPECT(items > 0); });
        QVERIFY(death.exitedClean);
        QVERIFY(death.err.empty());
    }

    void aViolatedExpectationAbortsAndNamesItself() {
        const int items = 3;
        const Death death = runForDeath([&] { ALLOT_EXPECT(items > 5); });
        QVERIFY(death.aborted);
        QVERIFY(!death.exitedClean);
        QVERIFY(death.err.find("assertion failed: items > 5") != std::string::npos);
        QVERIFY(death.err.find("allot_tests.cpp:") != std::string::npos);
    }
};
}  // namespace

QTEST_MAIN(AllotTests)
#include "allot_tests.moc"
