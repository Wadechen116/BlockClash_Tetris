#include "AdminApi.h"

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QVector>

namespace {
QByteArray overview(int online = 4) {
    // Counts remain internally coherent and vary between fixtures/sessions.
    return QJsonDocument(QJsonObject{
        {"observedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {"fresh", true}, {"source", "game-server-heartbeats"}, {"ttlSeconds", 30},
        {"onlinePlayers", online}, {"lobbyPlayers", online - 2}, {"queuedPlayers", 1},
        {"playingPlayers", 1}, {"connections", online + 2}, {"reportingServers", 1}
    }).toJson(QJsonDocument::Compact);
}
QByteArray unknownOverview() {
    return QJsonDocument(QJsonObject{
        {"observedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {"fresh", false}, {"source", "game-server-heartbeats"}, {"ttlSeconds", 30},
        {"onlinePlayers", QJsonValue::Null}, {"lobbyPlayers", QJsonValue::Null},
        {"queuedPlayers", QJsonValue::Null}, {"playingPlayers", QJsonValue::Null},
        {"connections", QJsonValue::Null}, {"reportingServers", QJsonValue::Null}
    }).toJson(QJsonDocument::Compact);
}

// A real loopback HTTP fixture. It does not replace QNetworkAccessManager or reach into AdminApi.
class HttpFixture : public QObject {
public:
    QTcpServer server;
    int overviewRequests = 0;
    int catalogRequests = 0;
    int orderRequests = 0;
    int lateResponseAttempts = 0;
    int overviewCode = 200;
    QByteArray overviewBody = overview();
    QString catalogSku = QStringLiteral("item_haste");
    int catalogVersion = 1;
    QJsonObject existingLocalized;
    bool holdOverview = false;
    QVector<QByteArray> authorizations;
    struct Mutation { QByteArray method; QByteArray path; QByteArray rawBody; QJsonObject body; };
    QVector<Mutation> mutations;

    HttpFixture() {
        connect(&server, &QTcpServer::newConnection, this, [this] {
            while (server.hasPendingConnections()) {
                QTcpSocket* socket = server.nextPendingConnection();
                socket->setParent(this);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
                connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
                    buffers.remove(socket); socket->deleteLater();
                });
            }
        });
    }
    bool listen() { return server.listen(QHostAddress::LocalHost, 0); }
    QString baseUrl() const { return QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()); }
    void releaseHeld(int code, const QByteArray& body) {
        const auto saved = held;
        held.clear();
        for (const auto& socket : saved) {
            ++lateResponseAttempts;
            if (socket && socket->state() == QAbstractSocket::ConnectedState) respond(socket, code, body);
        }
    }

private:
    QHash<QTcpSocket*, QByteArray> buffers;
    QVector<QPointer<QTcpSocket>> held;
    QJsonObject catalogItem() const {
        QJsonObject item{{"sku", catalogSku}, {"name", "Fixture combat item"}, {"kind", "item"},
            {"price", 35}, {"currency", "coins"}, {"stackable", true}, {"description", "Virtual game coins only"},
            {"active", true}, {"version", catalogVersion}};
        if (!existingLocalized.isEmpty()) item.insert("localized", existingLocalized);
        return item;
    }
    void respond(QTcpSocket* socket, int code, const QByteArray& body) {
        const QByteArray reason = code == 200 ? "OK" : code == 403 ? "Forbidden" : "Service Unavailable";
        const QByteArray response = "HTTP/1.1 " + QByteArray::number(code) + " " + reason
            + "\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size())
            + "\r\nConnection: close\r\nX-Request-Id: qt-http-fixture\r\n\r\n" + body;
        socket->write(response);
        socket->disconnectFromHost();
    }
    void read(QTcpSocket* socket) {
        QByteArray& data = buffers[socket];
        data += socket->readAll();
        const qsizetype headerEnd = data.indexOf("\r\n\r\n");
        if (headerEnd < 0) return;
        const QByteArray headers = data.left(headerEnd);
        const QList<QByteArray> lines = headers.split('\n');
        const QList<QByteArray> first = lines.value(0).trimmed().split(' ');
        const QByteArray method = first.value(0);
        const QByteArray path = first.value(1);
        QByteArray authorization;
        qint64 contentLength = 0;
        for (const QByteArray& line : lines) {
            const qsizetype colon = line.indexOf(':');
            if (colon <= 0) continue;
            const QByteArray name = line.left(colon).trimmed().toLower();
            if (name == "authorization")
                authorization = line.mid(colon + 1).trimmed();
            else if (name == "content-length") {
                bool ok = false;
                contentLength = line.mid(colon + 1).trimmed().toLongLong(&ok);
                if (!ok || contentLength < 0 || contentLength > 1024 * 1024) {
                    buffers.remove(socket); respond(socket, 400, "{}"); return;
                }
            }
        }
        // QNetworkAccessManager may split headers and the UTF-8 JSON body across TCP reads.
        // Do not consume or dispatch a request until Content-Length bytes have arrived.
        if (data.size() - headerEnd - 4 < contentLength) return;
        const QByteArray rawBody = data.mid(headerEnd + 4, contentLength);
        buffers.remove(socket);
        authorizations.append(authorization);
        if ((method == "POST" && path == "/admin/v1/catalog")
            || (method == "PATCH" && path.startsWith("/admin/v1/catalog/"))) {
            QJsonParseError parseError{};
            const QJsonDocument parsed = QJsonDocument::fromJson(rawBody, &parseError);
            if (parseError.error != QJsonParseError::NoError || !parsed.isObject()) {
                respond(socket, 400, "{}"); return;
            }
            const QJsonObject body = parsed.object();
            mutations.append(Mutation{method, path, rawBody, body});
            QJsonObject item = method == "POST" ? body : catalogItem();
            if (method == "PATCH") {
                for (const QString& field : QStringList{"name", "description", "price", "active"})
                    if (body.contains(field)) item.insert(field, body.value(field));
            }
            item.insert("version", method == "POST" ? 1 : body.value("expectedVersion").toInt() + 1);
            item.remove("expectedVersion");
            QJsonObject localized = method == "POST" ? QJsonObject{} : item.value("localized").toObject();
            const QJsonObject changes = body.value("localized").toObject();
            for (auto it = changes.constBegin(); it != changes.constEnd(); ++it) {
                if (it.value().isNull()) localized.remove(it.key());
                else localized.insert(it.key(), it.value());
            }
            if (!localized.isEmpty() || body.contains("localized")) item.insert("localized", localized);
            respond(socket, 200, QJsonDocument(QJsonObject{{"item", item}}).toJson(QJsonDocument::Compact));
        } else if (method == "GET" && path == "/admin/v1/catalog") {
            ++catalogRequests;
            respond(socket, 200, QJsonDocument(QJsonObject{{"items", QJsonArray{catalogItem()}}}).toJson(QJsonDocument::Compact));
        } else if (path == "/admin/v1/overview") {
            ++overviewRequests;
            if (holdOverview) held.append(QPointer<QTcpSocket>(socket));
            else respond(socket, overviewCode, overviewBody);
        } else if (path.startsWith("/admin/v1/orders?")) {
            ++orderRequests;
            const QJsonObject order{{"purchaseId", "fixture-order-01"}, {"sku", catalogSku}, {"qty", 1}, {"unitPrice", 35}, {"currency", "coins"}};
            respond(socket, 200, QJsonDocument(QJsonObject{{"orders", QJsonArray{order}}, {"limit", 50}, {"offset", 0}}).toJson(QJsonDocument::Compact));
        } else {
            respond(socket, 503, "{\"error\":{\"code\":\"unexpected_fixture_path\"}}");
        }
    }
};
}

class AdminOverviewTest : public QObject {
    Q_OBJECT
private slots:
    void loginPollAndBackgroundRefreshPreserveOperatorData();
    void staleAndFailedOverview_data();
    void staleAndFailedOverview();
    void logoutAbortsPendingReplyBeforeNewSession();
    void localizedMutationPayload_data();
    void localizedMutationPayload();
    void isolatedSurrogatesNeverSendMutation();
    void emojiDescriptionBoundary_data();
    void emojiDescriptionBoundary();
};

void AdminOverviewTest::loginPollAndBackgroundRefreshPreserveOperatorData() {
    HttpFixture fixture;
    QVERIFY(fixture.listen());
    AdminApi api;
    const QString key(40, QLatin1Char('a'));
    api.signIn(fixture.baseUrl(), key);
    QTRY_VERIFY_WITH_TIMEOUT(api.authenticated() && api.overviewFresh(), 3000);
    QCOMPARE(fixture.catalogRequests, 1);
    QCOMPARE(fixture.overviewRequests, 1); // Automatic first overview after catalog authorization.
    const QVariantList savedCatalog = api.catalog();
    QVERIFY(!savedCatalog.isEmpty());
    api.loadOrders();
    QTRY_VERIFY_WITH_TIMEOUT(!api.busy() && api.orders().size() == 1, 3000);
    const QVariantList savedOrders = api.orders();
    fixture.overviewBody = overview(7);
    api.refreshOverview();
    QTRY_VERIFY_WITH_TIMEOUT(!api.overviewBusy() && api.overview().value("onlinePlayers").toInt() == 7, 3000);
    QCOMPARE(api.catalog(), savedCatalog);
    QCOMPARE(api.orders(), savedOrders);
    const int beforePoll = fixture.overviewRequests;
    QTRY_VERIFY_WITH_TIMEOUT(fixture.overviewRequests > beforePoll, 8000); // Real five-second timer.
    QTRY_VERIFY_WITH_TIMEOUT(!api.overviewBusy(), 3000);
    QCOMPARE(api.catalog(), savedCatalog);
    QCOMPARE(api.orders(), savedOrders);
    for (const auto& header : fixture.authorizations) QCOMPARE(header, QByteArray("Bearer ") + key.toUtf8());
    api.signOut();
}

void AdminOverviewTest::staleAndFailedOverview_data() {
    QTest::addColumn<int>("status");
    QTest::addColumn<QByteArray>("body");
    QTest::addColumn<bool>("revoked");
    QTest::newRow("stale-null-counters") << 200 << unknownOverview() << false;
    QTest::newRow("service-unavailable") << 503 << QByteArray("{\"error\":{\"code\":\"unavailable\"}}") << false;
    QTest::newRow("invalid-json") << 200 << QByteArray("<html>not-json</html>") << false;
    QTest::newRow("admin-revoked") << 403 << QByteArray("{\"error\":{\"code\":\"forbidden\"}}") << true;
}

void AdminOverviewTest::staleAndFailedOverview() {
    QFETCH(int, status);
    QFETCH(QByteArray, body);
    QFETCH(bool, revoked);
    HttpFixture fixture;
    QVERIFY(fixture.listen());
    AdminApi api;
    api.signIn(fixture.baseUrl(), QString(40, QLatin1Char('b')));
    QTRY_VERIFY_WITH_TIMEOUT(api.authenticated() && api.overviewFresh(), 3000);
    const QVariantList catalog = api.catalog();
    fixture.overviewCode = status; fixture.overviewBody = body;
    const int before = fixture.overviewRequests;
    api.refreshOverview();
    QTRY_VERIFY_WITH_TIMEOUT(fixture.overviewRequests > before && !api.overviewBusy(), 3000);
    QVERIFY(!api.overviewFresh());
    QVERIFY(api.overview().isEmpty()); // Old counters are never retained as apparently healthy zeros.
    if (revoked) {
        QVERIFY(!api.authenticated());
        QVERIFY(api.catalog().isEmpty());
        const int stoppedAt = fixture.overviewRequests;
        api.refreshOverview();
        QTest::qWait(5300); // Covers the poll deadline; revoked credentials must not be reused.
        QCOMPARE(fixture.overviewRequests, stoppedAt);
    } else {
        QVERIFY(api.authenticated());
        QCOMPARE(api.catalog(), catalog);
        fixture.overviewCode = 200; fixture.overviewBody = overview(9);
        api.refreshOverview();
        QTRY_VERIFY_WITH_TIMEOUT(api.overviewFresh() && api.overview().value("onlinePlayers").toInt() == 9, 3000);
        QCOMPARE(api.catalog(), catalog);
    }
}

void AdminOverviewTest::logoutAbortsPendingReplyBeforeNewSession() {
    HttpFixture oldServer, newServer;
    QVERIFY(oldServer.listen()); QVERIFY(newServer.listen());
    oldServer.holdOverview = true;
    newServer.overviewBody = overview(6);
    newServer.catalogSku = QStringLiteral("item_obscure");
    AdminApi api;
    const QString oldKey(40, QLatin1Char('c')), newKey(40, QLatin1Char('d'));
    api.signIn(oldServer.baseUrl(), oldKey);
    QTRY_VERIFY_WITH_TIMEOUT(api.authenticated() && api.overviewBusy() && oldServer.overviewRequests == 1, 3000);
    api.signOut();
    QVERIFY(!api.authenticated()); QVERIFY(!api.overviewBusy()); QVERIFY(api.overview().isEmpty());
    api.signIn(newServer.baseUrl(), newKey);
    // Attempt a late success from the old session while the new session is signing in. The
    // socket may already be disconnected because abort worked; either way it must not publish 99.
    oldServer.releaseHeld(200, overview(99));
    QCOMPARE(oldServer.lateResponseAttempts, 1);
    QTRY_VERIFY_WITH_TIMEOUT(api.authenticated() && api.overviewFresh() && !api.overviewBusy(), 3000);
    QCOMPARE(api.overview().value("onlinePlayers").toInt(), 6);
    QCOMPARE(api.catalog().size(), 1);
    QCOMPARE(api.catalog().first().toMap().value("sku").toString(), QStringLiteral("item_obscure"));
    QTest::qWait(150); // Drain any old reply completion/error queued by cancellation.
    QCOMPARE(api.overview().value("onlinePlayers").toInt(), 6);
    QVERIFY(api.authenticated());
    for (const auto& header : oldServer.authorizations) QCOMPARE(header, QByteArray("Bearer ") + oldKey.toUtf8());
    for (const auto& header : newServer.authorizations) QCOMPARE(header, QByteArray("Bearer ") + newKey.toUtf8());
}

void AdminOverviewTest::localizedMutationPayload_data() {
    QTest::addColumn<bool>("update");
    QTest::addColumn<QString>("mode");
    QTest::addColumn<QString>("locale");
    const QStringList locales{"zh-CN", "en", "th", "vi", "ja", "ko", "ru"};
    for (const QString& locale : locales) {
        const QByteArray createName = "create-partial-" + locale.toLatin1();
        const QByteArray updateName = "update-partial-" + locale.toLatin1();
        const QByteArray removalName = "update-null-removal-" + locale.toLatin1();
        QTest::newRow(createName.constData()) << false << QStringLiteral("partial") << locale;
        QTest::newRow(updateName.constData()) << true << QStringLiteral("partial") << locale;
        QTest::newRow(removalName.constData()) << true << QStringLiteral("remove") << locale;
    }
    QTest::newRow("create-seven-locales") << false << QStringLiteral("all") << QString();
    QTest::newRow("update-seven-locales") << true << QStringLiteral("all") << QString();
    QTest::newRow("create-empty-map-omitted") << false << QStringLiteral("empty") << QString();
    QTest::newRow("update-empty-map-omitted") << true << QStringLiteral("empty") << QString();
}

void AdminOverviewTest::localizedMutationPayload() {
    QFETCH(bool, update);
    QFETCH(QString, mode);
    QFETCH(QString, locale);
    HttpFixture fixture;
    fixture.catalogVersion = 17;
    const QJsonObject retained{{"name", "Retained Russian name"}, {"description", "Retained description"}};
    const QString untouchedLocale = locale == QLatin1String("ru") ? QStringLiteral("ja") : QStringLiteral("ru");
    fixture.existingLocalized.insert(untouchedLocale, retained);
    if (mode == QLatin1String("remove")) fixture.existingLocalized.insert(locale, QJsonObject{{"name", "Remove me"}, {"description", "Remove me"}});
    QVERIFY(fixture.listen());
    AdminApi api;
    api.signIn(fixture.baseUrl(), QString(40, QLatin1Char('e')));
    QTRY_VERIFY_WITH_TIMEOUT(api.authenticated() && !api.busy(), 3000);

    const QString baseName = QStringLiteral("  Cafe") + QChar(0x0301) + QStringLiteral(" base  ");
    const QString baseDescription = QStringLiteral("  e") + QChar(0x0301) + QStringLiteral("\nbase description  ");
    const QString translatedName = QStringLiteral("  Cafe") + QChar(0x0301) + QStringLiteral(" localized  ");
    const QString translatedDescription = QStringLiteral("  a") + QChar(0x0301) + QStringLiteral("\nlocalized description  ");
    QVariantMap patch;
    QJsonObject expectedLocalized;
    if (mode == QLatin1String("remove")) {
        patch.insert(locale, QVariant());
        expectedLocalized.insert(locale, QJsonValue::Null);
    } else if (mode != QLatin1String("empty")) {
        const QStringList selected = mode == QLatin1String("all")
            ? QStringList{"zh-CN", "en", "th", "vi", "ja", "ko", "ru"} : QStringList{locale};
        for (const QString& selectedLocale : selected) {
            patch.insert(selectedLocale, QVariantMap{{"name", translatedName}, {"description", translatedDescription}});
            expectedLocalized.insert(selectedLocale, QJsonObject{{"name", translatedName.normalized(QString::NormalizationForm_C).trimmed()},
                {"description", translatedDescription.normalized(QString::NormalizationForm_C)}});
        }
    }
    QSignalSpy succeeded(&api, &AdminApi::mutationSucceeded);
    if (update) api.updateProduct(fixture.catalogSku, 17, baseName, baseDescription, 73, false, patch);
    else api.createProduct(QStringLiteral("localized_new"), baseName, QStringLiteral("item"), 73,
        QStringLiteral("coins"), true, baseDescription, false, patch);
    QTRY_VERIFY_WITH_TIMEOUT(succeeded.count() == 1 && !api.busy(), 3000);
    QVERIFY2(api.error().isEmpty(), qPrintable(api.error()));
    QCOMPARE(fixture.mutations.size(), 1); // One intended mutation, never a write per language.
    const auto mutation = fixture.mutations.first();
    QCOMPARE(mutation.method, update ? QByteArray("PATCH") : QByteArray("POST"));
    QCOMPARE(mutation.path, update ? QByteArray("/admin/v1/catalog/") + fixture.catalogSku.toUtf8() : QByteArray("/admin/v1/catalog"));
    QCOMPARE(mutation.body.value("name").toString(), baseName.normalized(QString::NormalizationForm_C).trimmed());
    QCOMPARE(mutation.body.value("description").toString(), baseDescription.normalized(QString::NormalizationForm_C));
    QCOMPARE(mutation.body.value("price").toInt(), 73);
    QCOMPARE(mutation.body.value("active").toBool(), false);
    if (update) {
        QCOMPARE(mutation.body.value("expectedVersion").toInt(), 17);
        QVERIFY(!mutation.body.contains("sku"));
    } else {
        QCOMPARE(mutation.body.value("sku").toString(), QStringLiteral("localized_new"));
        QVERIFY(!mutation.body.contains("expectedVersion"));
    }
    if (mode == QLatin1String("empty")) QVERIFY(!mutation.body.contains("localized"));
    else QCOMPARE(mutation.body.value("localized").toObject(), expectedLocalized);
    // Partial edits/deletions must not serialize untouched translations or canonical zh-TW.
    QVERIFY(!mutation.body.value("localized").toObject().contains("zh-TW"));
    if (mode == QLatin1String("partial") || mode == QLatin1String("remove")) {
        QCOMPARE(mutation.body.value("localized").toObject().size(), 1);
        QVERIFY(!mutation.body.value("localized").toObject().contains(untouchedLocale));
    }
    if (update && mode != QLatin1String("all")) {
        const QVariantMap localized = api.catalog().first().toMap().value("localized").toMap();
        QCOMPARE(localized.value(untouchedLocale).toMap(), retained.toVariantMap());
        if (mode == QLatin1String("remove")) QVERIFY(!localized.contains(locale));
    }
    QCOMPARE(fixture.catalogRequests, 1);
    api.signOut();
}

void AdminOverviewTest::isolatedSurrogatesNeverSendMutation() {
    HttpFixture fixture;
    QVERIFY(fixture.listen());
    AdminApi api;
    api.signIn(fixture.baseUrl(), QString(40, QLatin1Char('f')));
    QTRY_VERIFY_WITH_TIMEOUT(api.authenticated() && !api.busy(), 3000);
    const auto reject = [&](bool update, const QString& name, const QString& description, const QVariantMap& localized) {
        const qsizetype before = fixture.mutations.size();
        api.clearError();
        if (update) api.updateProduct(fixture.catalogSku, 1, name, description, 35, true, localized);
        else api.createProduct(QStringLiteral("unicode_new"), name, QStringLiteral("item"), 35,
            QStringLiteral("coins"), true, description, true, localized);
        QVERIFY(!api.busy());
        QVERIFY(!api.error().isEmpty());
        QTest::qWait(20); // Give a wrongly queued request the opportunity to reach the fixture.
        QCOMPARE(fixture.mutations.size(), before);
    };
    for (const bool update : {false, true}) {
        for (const ushort unit : {ushort(0xd800), ushort(0xdc00)}) {
            const QString invalid(1, QChar(unit));
            reject(update, invalid, QStringLiteral("Valid description"), {});
            reject(update, QStringLiteral("Valid name"), invalid, {});
            reject(update, QStringLiteral("Valid name"), QStringLiteral("Valid description"),
                QVariantMap{{"en", QVariantMap{{"name", invalid}, {"description", "Valid localized description"}}}});
            reject(update, QStringLiteral("Valid name"), QStringLiteral("Valid description"),
                QVariantMap{{"en", QVariantMap{{"name", "Valid localized name"}, {"description", invalid}}}});
        }
    }
    QCOMPARE(fixture.mutations.size(), 0);
}

void AdminOverviewTest::emojiDescriptionBoundary_data() {
    QTest::addColumn<bool>("update");
    QTest::newRow("create-valid-paired-surrogates") << false;
    QTest::newRow("update-valid-paired-surrogates") << true;
}

void AdminOverviewTest::emojiDescriptionBoundary() {
    QFETCH(bool, update);
    HttpFixture fixture;
    QVERIFY(fixture.listen());
    AdminApi api;
    api.signIn(fixture.baseUrl(), QString(40, QLatin1Char('g')));
    QTRY_VERIFY_WITH_TIMEOUT(api.authenticated() && !api.busy(), 3000);
    const char32_t smile = 0x1f600;
    const QString emoji = QString::fromUcs4(&smile, 1);
    const QString name = emoji.repeated(96);
    const QString description = emoji.repeated(4096);
    const QVariantMap localized{{"en", QVariantMap{{"name", name}, {"description", description}}}};
    QSignalSpy succeeded(&api, &AdminApi::mutationSucceeded);
    if (update) api.updateProduct(fixture.catalogSku, 1, name, description, 35, true, localized);
    else api.createProduct(QStringLiteral("emoji_new"), name, QStringLiteral("item"), 35,
        QStringLiteral("coins"), true, description, true, localized);
    QTRY_VERIFY_WITH_TIMEOUT(succeeded.count() == 1 && !api.busy(), 3000);
    QVERIFY2(api.error().isEmpty(), qPrintable(api.error()));
    QCOMPARE(fixture.mutations.size(), 1);
    const QJsonObject body = fixture.mutations.first().body;
    QCOMPARE(body.value("description").toString(), description);
    QCOMPARE(body.value("description").toString().toUcs4().size(), 4096);
    QCOMPARE(body.value("localized").toObject().value("en").toObject().value("description").toString(), description);
    QCOMPARE(body.value("name").toString().toUcs4().size(), 96);
}

QTEST_GUILESS_MAIN(AdminOverviewTest)
#include "tst_admin_overview.moc"
