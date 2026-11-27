#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>

#include "budgets.h"
#include "calibration.h"
#include "mcpserver.h"
#include "readings.h"
#include "report.h"
#include "scanner.h"
#include "store.h"
#include "theme.h"
#include "translator.h"

namespace {
const qint64 Hour = 3600 * 1000;

QByteArray assistantLine(const QString &id, const QString &ts, qint64 out, const QString &cwd = "/work/app",
                         const QString &model = "claude-opus-5-5", bool iterations = false) {
    QJsonObject usage{{"input_tokens", iterations ? 0 : 10}, {"output_tokens", iterations ? 0 : out},
                      {"cache_read_input_tokens", iterations ? 0 : 1000}, {"cache_creation_input_tokens", 0}};
    if (iterations)
        usage.insert("iterations", QJsonArray{QJsonObject{{"input_tokens", 10}, {"output_tokens", out},
                                                          {"cache_read_input_tokens", 1000},
                                                          {"cache_creation", QJsonObject{{"ephemeral_5m_input_tokens", 0},
                                                                                          {"ephemeral_1h_input_tokens", 200}}}}});
    const QJsonObject line{{"type", "assistant"}, {"timestamp", ts}, {"sessionId", "s1"}, {"cwd", cwd},
                           {"message", QJsonObject{{"id", id}, {"model", model}, {"usage", usage}}}};
    return QJsonDocument(line).toJson(QJsonDocument::Compact) + "\n";
}

const char *StatusLineFixture = R"({"rate_limits":{
            "five_hour":{"used_percentage":42.3,"resets_at":1796000000},
            "seven_day":{"used_percentage":89.1,"resets_at":"2026-12-03T13:00:00Z"}}})";
const char *OmarchyFixture = R"json({"limitsFetchedAt":1795815372408,"limits":[
            {"label":"Weekly (7-day)","percent":0.89,"resetsAt":"2026-12-03T13:00:00+00:00"},
            {"label":"Fable Weekly","percent":0.94}]})json";

void write(const QString &path, const QByteArray &contents, bool append = false) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY(file.open(append ? QIODevice::Append : QIODevice::WriteOnly));
    file.write(contents);
}
}

class AllotTests : public QObject {
    Q_OBJECT

private slots:
    void parsesAssistantResponses() {
        Message m;
        QString cwd;
        QVERIFY(Scanner::parseLine(assistantLine("msg_1", "2026-11-27T10:00:00.000Z", 500), m, &cwd));
        QCOMPARE(m.id, QString("msg_1"));
        QCOMPARE(m.tokens.output, 500);
        QCOMPARE(m.tokens.cacheRead, 1000);
        QCOMPARE(m.family, QString("opus"));
        QCOMPARE(cwd, QString("/work/app"));
    }

    void prefersIterationsOverZeroTopLevel() {
        Message m;
        QVERIFY(Scanner::parseLine(assistantLine("msg_2", "2026-11-27T10:00:00.000Z", 1306, "/w", "claude-opus-5-5", true), m));
        QCOMPARE(m.tokens.output, 1306);
        QCOMPARE(m.tokens.cacheWrite1h, 200);
    }

    void skipsSyntheticAndUserLines() {
        Message m;
        QVERIFY(!Scanner::parseLine(assistantLine("msg_3", "2026-11-27T10:00:00.000Z", 5, "/w", "<synthetic>"), m));
        QVERIFY(!Scanner::parseLine("{\"type\":\"user\",\"message\":{\"content\":\"hi\"}}", m));
    }

    void chargesWorktreesToTheirProject() {
        QCOMPARE(Scanner::canonicalProject("/home/me/app/.claude/worktrees/spike"), QString("/home/me/app"));
        QCOMPARE(Scanner::canonicalProject("/home/me/app/"), QString("/home/me/app"));
    }

    void scansIncrementallyAndDeduplicates() {
        QTemporaryDir dir;
        const QString projects = dir.filePath("projects"), file = projects + "/-work-app/s1.jsonl";
        // Claude Code writes a streamed response more than once; one row counts.
        write(file, assistantLine("msg_a", "2026-11-27T10:00:00.000Z", 100) + assistantLine("msg_a", "2026-11-27T10:00:00.000Z", 100)
                        + assistantLine("msg_b", "2026-11-27T10:01:00.000Z", 50));
        Store store(dir.filePath("allot.db"));
        QVERIFY(store.ok());
        Scanner scanner(store, projects);
        scanner.scanAll();
        QSqlQuery q(store.db());
        q.exec("SELECT COUNT(*), SUM(output), MIN(project) FROM messages");
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 2);
        QCOMPARE(q.value(1).toLongLong(), 150);
        QCOMPARE(q.value(2).toString(), QString("/work/app"));

        // Only the appended line is read next time, and a half-written line waits.
        write(file, assistantLine("msg_c", "2026-11-27T10:02:00.000Z", 7) + "{\"type\":\"assist", true);
        const ScanResult second = scanner.scanAll();
        QCOMPARE(second.messages, 1);
        q.exec("SELECT COUNT(*) FROM messages");
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 3);
    }

    void subagentTranscriptsBelongToTheProject() {
        QTemporaryDir dir;
        const QString projects = dir.filePath("projects");
        write(projects + "/-work-app/s1.jsonl", assistantLine("msg_main", "2026-11-27T10:00:00.000Z", 1));
        write(projects + "/-work-app/s1/subagents/agent-1.jsonl", assistantLine("msg_sub", "2026-11-27T10:00:00.000Z", 2));
        Store store(dir.filePath("allot.db"));
        Scanner(store, projects).scanAll();
        QSqlQuery q(store.db());
        q.exec("SELECT COUNT(DISTINCT project), COUNT(*) FROM messages");
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 1);
        QCOMPARE(q.value(1).toInt(), 2);
    }

    void nnlsSolvesAndStaysNonNegative() {
        const QVector<double> x = Calibration::nnls({{1, 0}, {0, 1}, {1, 1}}, {2, 3, 5});
        QVERIFY(qAbs(x[0] - 2) < 1e-6);
        QVERIFY(qAbs(x[1] - 3) < 1e-6);
        const QVector<double> clamped = Calibration::nnls({{1}, {1}}, {-1, -2});
        QCOMPARE(clamped[0], 0.0);
    }

    // Synthetic history with known weights: opus 2e-6 and sonnet 1e-6 points
    // per unit. The fit must recover them, and a step inflated by usage from
    // elsewhere must be dropped rather than bend the fit.
    void calibrationRecoversKnownWeights() {
        QVector<Sample> samples;
        QVector<Reading> readings;
        double percent = 0;
        const qint64 reset = 100 * Hour;
        qint64 t = 0;
        for (int step = 0; step < 20; ++step) {
            const double opus = 300000 + 50000 * (step % 4), sonnet = 200000 + 90000 * (step % 3);
            samples.append({t + Hour / 4, "opus", opus});
            samples.append({t + Hour / 2, "sonnet", sonnet});
            percent += 2e-6 * opus + 1e-6 * sonnet + (step == 7 ? 5.0 : 0.0);
            t += Hour;
            readings.append({t, "weekly", percent, reset, "statusline"});
        }
        readings.prepend({0, "weekly", 0, reset, "statusline"});
        const Fit fit = Calibration::fit("weekly", readings, samples, 0.5);
        QVERIFY(fit.calibrated);
        QCOMPARE(fit.outliers, 1);
        QVERIFY2(qAbs(fit.perUnit.value("opus") - 2e-6) < 2e-8, qPrintable(QString::number(fit.perUnit.value("opus"))));
        QVERIFY(qAbs(fit.perUnit.value("sonnet") - 1e-6) < 2e-8);
        // A family it never saw is priced from the ones it did.
        QVERIFY(fit.percentFor("haiku", 1e6) > 0);
    }

    void uncalibratedFitUsesPriceRatios() {
        const Fit fit = Calibration::fit("weekly", {}, {{0, "opus", 10}, {1, "haiku", 10}}, 0.5);
        QVERIFY(!fit.calibrated);
        QCOMPARE(fit.perUnit.value("opus") / fit.perUnit.value("haiku"), 5.0);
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
        const auto omarchy = Readings::fromOmarchyRecord(record);
        QCOMPARE(omarchy.size(), 2);
        QCOMPARE(omarchy[0].percent, 89.0);
        // Fable's own allowance is a window of its own.
        QCOMPARE(omarchy[1].window, QString("fable"));
        QCOMPARE(omarchy[1].percent, 94.0);
    }

    void recordsOnlyChangedReadings() {
        QTemporaryDir dir;
        Store store(dir.filePath("allot.db"));
        QCOMPARE(Readings::record(store, {{1000, "weekly", 10, 5000, "statusline"}}), 1);
        QCOMPARE(Readings::record(store, {{2000, "weekly", 10, 5000, "statusline"}}), 0);
        QCOMPARE(Readings::record(store, {{3000, "weekly", 10.1, 5000, "statusline"}}), 1);
    }

    void reportSplitsTheOfficialPercentage() {
        QTemporaryDir dir;
        const QString projects = dir.filePath("projects");
        const QDateTime now = QDateTime::fromString("2026-11-27T12:00:00Z", Qt::ISODate);
        write(projects + "/-work-a/s.jsonl", assistantLine("m1", "2026-11-27T11:00:00.000Z", 3000, "/work/a"));
        write(projects + "/-work-b/s.jsonl", assistantLine("m2", "2026-11-27T11:00:00.000Z", 1000, "/work/b"));
        Store store(dir.filePath("allot.db"));
        Scanner(store, projects).scanAll();
        Readings::record(store, {{now.toMSecsSinceEpoch() - Hour, "weekly", 40, now.toMSecsSinceEpoch() + 24 * Hour, "omarchy"}});
        Budgets budgets(dir.filePath("budgets.json"));
        budgets.set("/work/a", {20, -1});
        const Report r = Reports::build(store, budgets, now.toMSecsSinceEpoch());
        QVERIFY(r.weekly.known);
        QCOMPARE(r.weekly.current, 40.0);
        const ProjectUsage *a = r.find("/work/a/src");
        QVERIFY(a);
        QVERIFY(a->weekly.percent > r.find("/work/b")->weekly.percent);
        QVERIFY(qAbs(a->weekly.percent + r.find("/work/b")->weekly.percent - 40) < 1e-6);
        QCOMPARE(a->weekly.state(), QString("over"));
        QVERIFY(!r.find("/elsewhere"));
    }

    void budgetsRoundTripAtomically() {
        QTemporaryDir dir;
        Budgets budgets(dir.filePath("nested/budgets.json"));
        budgets.set("/work/a", {25, 40});
        QVERIFY(budgets.save());
        Budgets loaded(dir.filePath("nested/budgets.json"));
        QVERIFY(loaded.load());
        QCOMPARE(loaded.get("/work/a").weekly, 25.0);
        QCOMPARE(loaded.get("/work/a").session, 40.0);
        loaded.set("/work/a", {});
        QVERIFY(!loaded.get("/work/a").isSet());
    }

    void mcpServesToolsAndTheSkill() {
        McpServer server("/work/a");
        const QJsonObject init = server.handle({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"},
                                                {"params", QJsonObject{{"protocolVersion", "2025-06-18"}}}});
        QCOMPARE(init["result"].toObject()["protocolVersion"].toString(), QString("2025-06-18"));
        QVERIFY(init["result"].toObject()["capabilities"].toObject()["extensions"].toObject()
                    .contains("io.modelcontextprotocol/skills"));
        QVERIFY(server.handle({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}).isEmpty());

        const QJsonObject tools = server.handle({{"jsonrpc", "2.0"}, {"id", 2}, {"method", "tools/list"}});
        QCOMPARE(tools["result"].toObject()["tools"].toArray().size(), 2);

        const QJsonObject skills = server.handle({{"jsonrpc", "2.0"}, {"id", 3}, {"method", "skills/list"}});
        const QJsonObject skill = skills["result"].toObject()["skills"].toArray().first().toObject();
        QCOMPARE(skill["uri"].toString(), QString("skill://budget/SKILL.md"));
        QCOMPARE(skill["frontmatter"].toObject()["name"].toString(), QString("budget"));

        const QJsonObject read = server.handle({{"jsonrpc", "2.0"}, {"id", 4}, {"method", "resources/read"},
                                                {"params", QJsonObject{{"uri", "skill://budget/SKILL.md"}}}});
        const QString text = read["result"].toObject()["contents"].toArray().first().toObject()["text"].toString();
        QVERIFY(text.startsWith("---\nname: budget\n"));
        // The listed digest is the served file's.
        const QString digest = "sha256:" + QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex();
        QCOMPARE(skill["resources"].toArray().first().toObject()["digest"].toString(), digest);

        // A 2026-07-28 request gets the stateless result envelope.
        const QJsonObject meta{{"io.modelcontextprotocol/protocolVersion", "2026-07-28"}};
        const QJsonObject stateless = server.handle({{"jsonrpc", "2.0"}, {"id", 7}, {"method", "tools/list"},
                                                     {"params", QJsonObject{{"_meta", meta}}}})["result"].toObject();
        QCOMPARE(stateless["resultType"].toString(), QString("complete"));
        QCOMPARE(stateless["_meta"].toObject()["io.modelcontextprotocol/serverInfo"].toObject()["name"].toString(), QString("allot"));
        QCOMPARE(server.handle({{"jsonrpc", "2.0"}, {"id", 8}, {"method", "skills/list"}, {"params", QJsonObject{{"_meta", meta}}}})
                     ["result"].toObject()["cacheScope"].toString(), QString("public"));
        QVERIFY(!server.handle({{"jsonrpc", "2.0"}, {"id", 9}, {"method", "tools/list"}})["result"].toObject().contains("resultType"));

        const QJsonObject unknown = server.handle({{"jsonrpc", "2.0"}, {"id", 5}, {"method", "nope"}});
        QCOMPARE(unknown["error"].toObject()["code"].toInt(), -32601);
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QString("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QString("black"));
        QVERIFY(theme.dark());
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        write(dir.path() + "/theme/colors.toml",
              "mode = \"light\"\naccent = \"#112233\"\nbackground = \"#fafafa\"\nred = \"#aa0000\"\n");
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QString("#112233"));
        QCOMPARE(theme.accentForeground(), QString("white"));
        QCOMPARE(theme.background(), QString("#fafafa"));
        QCOMPARE(theme.danger(), QString("#aa0000"));
        QVERIFY(!theme.dark());
    }

    void themeFollowsHyprlandRoundingAndFont() {
        QTemporaryDir dir;
        const QString response = dir.filePath("response.json"), command = dir.filePath("hyprctl"),
                      font = dir.filePath("font");
        write(command, "#!/bin/sh\ncat '" + response.toUtf8() + "'\n");
        write(font, "#!/bin/sh\necho 'Test Mono'\n");
        for (const auto &f : {command, font})
            QVERIFY(QFile::setPermissions(f, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        write(response, "{\"int\":0}");
        Theme theme(dir.path(), nullptr, command, font);
        QCOMPARE(theme.radius(), 0);
        write(response, "{\"int\":6}");
        QTRY_COMPARE(theme.radius(), 6);
        QTRY_COMPARE(theme.fontFamily(), QString("Test Mono"));
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        write(dir.path() + "/language", "pt-BR\n");
        write(dir.path() + "/pt.json", "{\"Save\": \"Guardar\", \"Open\": \"Abrir\"}");
        write(dir.path() + "/pt-BR.json", "{\"Save\": \"Salvar\"}");
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
    }

    void shippedCatalogsAreValid() {
        for (const auto &name : QDir(":/i18n").entryList()) {
            QFile file(":/i18n/" + name);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QJsonParseError error;
            QJsonDocument::fromJson(file.readAll(), &error);
            QVERIFY2(error.error == QJsonParseError::NoError, qPrintable(name));
        }
    }
};

QTEST_MAIN(AllotTests)
#include "allot_tests.moc"
