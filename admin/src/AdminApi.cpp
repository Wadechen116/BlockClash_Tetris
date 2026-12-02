#include "AdminApi.h"

#include <QJsonArray>
#include <QDateTime>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimer>
#include <QUuid>
#include <cmath>
#include <memory>

namespace {
constexpr qsizetype kMaxResponse = 1024 * 1024;
constexpr int kPageSize = 50;
bool wellFormedUtf16(const QString& value) {
    // Reject isolated code units before normalization/toUcs4 can replace them. A valid
    // high+low pair represents one supplementary codepoint and remains permitted.
    for (qsizetype i = 0; i < value.size(); ++i) {
        const ushort code = value.at(i).unicode();
        if (code >= 0xd800 && code <= 0xdbff) {
            if (i + 1 >= value.size()) return false;
            const ushort next = value.at(i + 1).unicode();
            if (next < 0xdc00 || next > 0xdfff) return false;
            ++i;
        } else if (code >= 0xdc00 && code <= 0xdfff) return false;
    }
    return true;
}
bool integer(const QJsonValue& value, double minimum, double maximum) {
    if (!value.isDouble()) return false;
    const double n = value.toDouble();
    return std::isfinite(n) && std::floor(n) == n && n >= minimum && n <= maximum;
}
QString serverMessage(const QJsonObject& object) {
    const QJsonObject nested = object.value(QStringLiteral("error")).toObject();
    const QJsonObject& source = nested.isEmpty() ? object : nested;
    const QString code = source.value(QStringLiteral("code")).toString().left(80);
    QString message = source.value(QStringLiteral("message")).toString();
    if (message.isEmpty()) message = source.value(QStringLiteral("msg")).toString();
    message = message.left(300);
    return code.isEmpty() ? message : (code + QStringLiteral("：") + message);
}
}

AdminApi::AdminApi(QObject* parent) : QObject(parent), network_(this) {
    // The operator key is never sent to a redirected host.
    network_.setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
    overviewPoll_.setInterval(5000);
    connect(&overviewPoll_, &QTimer::timeout, this, &AdminApi::refreshOverview);
    overviewExpiry_.setInterval(1000);
    connect(&overviewExpiry_, &QTimer::timeout, this, [this] {
        if (overviewFresh_ && overviewAge_.isValid() && overviewAge_.elapsed() >= overviewTtlSeconds_ * 1000)
            invalidateOverview(QStringLiteral("資料逾時"), QStringLiteral("超過資料有效時間，等待伺服器重新回報。"));
    });
}
AdminApi::~AdminApi() { clearSession(); }

bool AdminApi::validPrice(double value) {
    return std::isfinite(value) && std::floor(value) == value && value >= 1 && value <= 10000000;
}
bool AdminApi::validSku(const QString& value) {
    static const QRegularExpression expression(QStringLiteral("^[A-Za-z0-9_.:-]{1,64}$"));
    return expression.match(value).hasMatch();
}
bool AdminApi::validText(const QString& value, int maximum, bool allowEmpty) {
    if (!wellFormedUtf16(value)) return false;
    if (value.normalized(QString::NormalizationForm_C).trimmed().toUcs4().size() > maximum || (!allowEmpty && value.trimmed().isEmpty())) return false;
    for (const QChar c : value)
        if (c.category() == QChar::Other_Control || c.category() == QChar::Other_Format) return false;
    return true;
}
bool AdminApi::validDescription(const QString& value) {
    if (!wellFormedUtf16(value)) return false;
    if (value.normalized(QString::NormalizationForm_C).toUcs4().size() > 4096) return false;
    for (const QChar c : value) {
        const ushort code = c.unicode();
        if (c.category() == QChar::Other_Format || code <= 8 || code == 11 || code == 12
            || (code >= 14 && code <= 31) || code == 127) return false;
    }
    return true;
}
bool AdminApi::catalogItem(const QJsonObject& item) {
    const bool baseValid = validSku(item.value("sku").toString()) && validText(item.value("name").toString(), 96)
        && validDescription(item.value("description").toString())
        && integer(item.value("price"), 1, 10000000) && integer(item.value("version"), 1, 2147483647)
        && item.value("active").isBool() && item.value("stackable").isBool()
        && QStringList{"theme", "skin", "effect", "item"}.contains(item.value("kind").toString())
        && QStringList{"coins", "gems"}.contains(item.value("currency").toString());
    if (!baseValid) return false;
    const QJsonValue localized = item.value("localized");
    if (localized.isUndefined()) return true; // Older servers expose only the base zh-TW fields.
    if (!localized.isObject()) return false;
    const QJsonObject entries = localized.toObject();
    const QStringList locales{"zh-TW", "zh-CN", "en", "th", "vi", "ja", "ko", "ru"};
    for (auto it = entries.constBegin(); it != entries.constEnd(); ++it)
        if (!locales.contains(it.key()) || !it.value().isObject() || !translatedEntry(it.value().toObject())) return false;
    return true;
}

bool AdminApi::translatedEntry(const QJsonObject& entry) {
    return entry.size() == 2 && entry.value("name").isString() && validText(entry.value("name").toString(), 96)
        && entry.value("description").isString() && validDescription(entry.value("description").toString());
}

bool AdminApi::localizedPatch(const QVariantMap& localized, bool allowRemoval, QJsonObject& normalized) {
    const QStringList locales{"zh-CN", "en", "th", "vi", "ja", "ko", "ru"};
    if (localized.size() > locales.size()) return false;
    for (auto it = localized.constBegin(); it != localized.constEnd(); ++it) {
        if (!locales.contains(it.key())) return false; // zh-TW must use the canonical base fields.
        const QJsonValue value = QJsonValue::fromVariant(it.value());
        if (value.isNull()) {
            if (!allowRemoval) return false;
            normalized.insert(it.key(), QJsonValue::Null);
            continue;
        }
        if (!value.isObject() || !translatedEntry(value.toObject())) return false;
        const QJsonObject entry = value.toObject();
        normalized.insert(it.key(), QJsonObject{
            {"name", entry.value("name").toString().normalized(QString::NormalizationForm_C).trimmed()},
            {"description", entry.value("description").toString().normalized(QString::NormalizationForm_C)}});
    }
    return true;
}

QJsonObject AdminApi::normalizedCatalogItem(QJsonObject item) {
    QJsonObject localized = item.value("localized").toObject();
    localized.insert("zh-TW", QJsonObject{{"name", item.value("name").toString()}, {"description", item.value("description").toString()}});
    item.insert("localized", localized);
    int missing = 0;
    for (const QString& locale : QStringList{"zh-CN", "en", "th", "vi", "ja", "ko", "ru"})
        if (!localized.contains(locale)) ++missing;
    item.insert("missingTranslationCount", missing);
    return item;
}

void AdminApi::fail(const QString& message) { error_ = message; emit changed(); }
void AdminApi::clearError() { error_.clear(); emit changed(); }
void AdminApi::clearSession(bool keepError) {
    overviewPoll_.stop(); overviewExpiry_.stop(); overviewAge_.invalidate();
    if (overviewPending_) {
        QNetworkReply* reply = overviewPending_.data();
        overviewPending_ = nullptr;
        reply->disconnect(this); reply->abort(); reply->deleteLater();
    }
    overview_.clear(); overviewFresh_ = false; overviewTtlSeconds_ = 30;
    overviewStatus_ = QStringLiteral("尚未連線"); overviewError_.clear();
    overviewRequestId_.clear(); overviewObservedAt_.clear();
    if (pending_) {
        QNetworkReply* reply = pending_.data();
        pending_ = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    key_.fill('\0');
    key_.clear();
    network_.clearAccessCache();
    authenticated_ = false;
    uncertain_ = false;
    response_.clear(); failureReason_.clear();
    catalog_.clear(); orders_.clear(); audit_.clear(); profile_.clear();
    ordersOffset_ = 0; auditOffset_ = 0; ordersNext_ = false; auditNext_ = false;
    if (!keepError) { error_.clear(); requestId_.clear(); }
    status_ = QStringLiteral("尚未連線驗證");
    emit overviewChanged();
}
void AdminApi::signOut() { clearSession(); emit changed(); }

void AdminApi::signIn(const QString& base, const QString& key) {
    if (busy()) { fail(QStringLiteral("請等待目前請求完成，或先登出取消。")); return; }
    const QUrl candidate = QUrl::fromEncoded(base.trimmed().toUtf8(), QUrl::StrictMode);
    const QString host = candidate.host().toLower();
    const bool loopback = host == QLatin1String("127.0.0.1") || host == QLatin1String("localhost") || host == QLatin1String("::1");
    const bool schemeAllowed = candidate.scheme() == QLatin1String("https")
        || (candidate.scheme() == QLatin1String("http") && loopback);
    if (!candidate.isValid() || host.isEmpty() || !schemeAllowed || !candidate.userInfo().isEmpty()
        || candidate.hasQuery() || candidate.hasFragment() || (candidate.path() != QLatin1String("/") && !candidate.path().isEmpty())
        || candidate.port(443) < 1 || candidate.port(443) > 65535) {
        fail(QStringLiteral("服務位址需為 HTTPS 根網址；只有 localhost、127.0.0.1、[::1] 開發環境可用 HTTP。不可含帳密、路徑、查詢或 fragment。"));
        return;
    }
    if (key.size() < 32 || key.size() > 512) { fail(QStringLiteral("管理員密鑰長度需為 32–512 字元。")); return; }
    for (const QChar c : key)
        if (c.unicode() < 33 || c.unicode() > 126) { fail(QStringLiteral("管理員密鑰不可含空白或非 ASCII 字元。")); return; }
    clearSession();
    base_ = candidate.adjusted(QUrl::RemovePath | QUrl::RemoveQuery | QUrl::RemoveFragment);
    key_ = key.toUtf8();
    status_ = QStringLiteral("驗證管理員權限中…");
    refreshCatalog();
}

bool AdminApi::writable() {
    if (!authenticated_) { fail(QStringLiteral("請先連線並驗證管理員權限。")); return false; }
    if (busy()) { fail(QStringLiteral("目前仍有請求執行中，請勿重複提交。")); return false; }
    if (uncertain_) { fail(QStringLiteral("上次變更的結果尚未確認。請先重新整理商品，核對版本後再操作。")); return false; }
    return true;
}
void AdminApi::refreshCatalog() { request(Operation::Catalog, QStringLiteral("/admin/v1/catalog")); }

void AdminApi::invalidateOverview(const QString& status, const QString& error) {
    overview_.clear(); overviewFresh_ = false; overviewAge_.invalidate();
    overviewStatus_ = status; overviewError_ = error;
    emit overviewChanged();
}

bool AdminApi::applyOverview(const QJsonObject& object) {
    const QString observed = object.value("observedAt").toString();
    if (!QDateTime::fromString(observed, Qt::ISODateWithMs).isValid()
        && !QDateTime::fromString(observed, Qt::ISODate).isValid()) return false;
    if (!object.value("fresh").isBool() || object.value("source").toString() != QLatin1String("game-server-heartbeats")
        || !integer(object.value("ttlSeconds"), 30, 30)) return false;
    const QStringList counters{"onlinePlayers", "lobbyPlayers", "queuedPlayers", "playingPlayers", "connections", "reportingServers"};
    const bool fresh = object.value("fresh").toBool();
    for (const QString& field : counters) {
        const QJsonValue value = object.value(field);
        if (!fresh && value.isNull()) continue;
        if (!integer(value, 0, 2147483647)) return false;
    }
    overviewObservedAt_ = observed;
    overviewTtlSeconds_ = 30;
    if (!fresh) {
        const QJsonValue reporting = object.value("reportingServers");
        invalidateOverview(reporting.isNull() ? QStringLiteral("資料逾時／尚無伺服器回報")
            : reporting.toInt() == 0 ? QStringLiteral("尚無伺服器回報") : QStringLiteral("資料逾時"));
        return true;
    }
    if (object.value("reportingServers").toInt() < 1) return false;
    overview_ = object.toVariantMap(); overviewFresh_ = true; overviewAge_.restart();
    overviewStatus_ = QStringLiteral("即時資料 · 每 5 秒更新"); overviewError_.clear();
    return true;
}

void AdminApi::refreshOverview() {
    // Background reads never block operator controls, replace form data, or queue behind a write.
    if (!authenticated_ || key_.isEmpty() || busy() || overviewPending_) return;
    QNetworkRequest request(QUrl(base_.toString() + QStringLiteral("/admin/v1/overview")));
    request.setPriority(QNetworkRequest::LowPriority);
    request.setTransferTimeout(10000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    request.setRawHeader("Authorization", "Bearer " + key_);
    request.setRawHeader("Accept", "application/json");
    overviewRequestId_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    request.setRawHeader("X-Request-Id", overviewRequestId_.toUtf8());
    QNetworkReply* reply = network_.get(request);
    overviewPending_ = reply;
    reply->setReadBufferSize(kMaxResponse + 1);
    const auto data = std::make_shared<QByteArray>();
    const auto failure = std::make_shared<QString>();
    QTimer::singleShot(10000, reply, [this, reply, failure] {
        if (overviewPending_ != reply) return;
        *failure = QStringLiteral("即時資料請求逾時（10 秒）。"); reply->abort();
    });
    connect(reply, &QNetworkReply::metaDataChanged, this, [this, reply, failure] {
        if (overviewPending_ == reply && reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > kMaxResponse) {
            *failure = QStringLiteral("即時資料回應超過大小上限。"); reply->abort();
        }
    });
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, data, failure] {
        if (overviewPending_ != reply) return;
        data->append(reply->read(kMaxResponse - data->size() + 1));
        if (data->size() > kMaxResponse) { *failure = QStringLiteral("即時資料回應超過大小上限。"); reply->abort(); }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, data, failure] {
        if (overviewPending_ != reply) { reply->deleteLater(); return; }
        data->append(reply->read(kMaxResponse - data->size() + 1));
        overviewPending_ = nullptr;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QString responseId = QString::fromUtf8(reply->rawHeader("X-Request-Id"));
        if (!responseId.isEmpty() && responseId.size() <= 128) overviewRequestId_ = responseId;
        QJsonParseError parseError{};
        const QJsonDocument document = QJsonDocument::fromJson(*data, &parseError);
        if (code == 401 || code == 403) {
            clearSession();
            error_ = QStringLiteral("管理員驗證失效，請重新連線。");
            emit changed();
        } else if (!failure->isEmpty() || data->size() > kMaxResponse) {
            invalidateOverview(QStringLiteral("資料逾時"), failure->isEmpty() ? QStringLiteral("即時資料回應超過大小上限。") : *failure);
        } else if (code < 200 || code >= 300 || reply->error() != QNetworkReply::NoError) {
            invalidateOverview(QStringLiteral("資料逾時"), code ? QStringLiteral("即時資料讀取失敗（HTTP %1），不顯示舊數字。 ").arg(code)
                : QStringLiteral("無法讀取即時資料，不顯示舊數字。"));
        } else if (parseError.error != QJsonParseError::NoError || !document.isObject() || !applyOverview(document.object())) {
            invalidateOverview(QStringLiteral("資料逾時"), QStringLiteral("即時資料格式不符合契約。"));
        }
        reply->deleteLater();
        emit overviewChanged();
    });
    emit overviewChanged();
}
void AdminApi::loadOrders(int offset) {
    if (offset < 0 || offset > 10000 || offset % kPageSize != 0) { fail(QStringLiteral("訂單分頁範圍無效。")); return; }
    request(Operation::Orders, QStringLiteral("/admin/v1/orders?limit=50&offset=%1").arg(offset), "GET", {}, offset);
}
void AdminApi::loadAudit(int offset) {
    if (offset < 0 || offset > 10000 || offset % kPageSize != 0) { fail(QStringLiteral("稽核分頁範圍無效。")); return; }
    request(Operation::Audit, QStringLiteral("/admin/v1/audit?limit=50&offset=%1").arg(offset), "GET", {}, offset);
}
void AdminApi::lookupPlayer(const QString& playerId) {
    static const QRegularExpression uuid(QStringLiteral("^[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[1-8][0-9A-Fa-f]{3}-[89ABab][0-9A-Fa-f]{3}-[0-9A-Fa-f]{12}$"));
    const QString id = playerId.trimmed();
    if (!uuid.match(id).hasMatch()) { fail(QStringLiteral("請輸入有效的玩家 UUID。")); return; }
    if (!busy()) profile_.clear();
    request(Operation::Profile, QStringLiteral("/admin/v1/players/%1/profile").arg(id));
}
void AdminApi::updateProduct(const QString& sku, int version, const QString& name,
                             const QString& description, double price, bool active, const QVariantMap& localized) {
    if (!writable()) return;
    if (!validSku(sku) || version < 1 || version > 2147483646 || !validText(name, 96) || !validDescription(description) || !validPrice(price)) {
        fail(QStringLiteral("商品欄位無效：名稱 1–96 字、說明最多 4096 字、價格為 1–10,000,000 的整數，且版本不可超出更新範圍。")); return;
    }
    QJsonObject translations;
    if (!localizedPatch(localized, true, translations)) {
        fail(QStringLiteral("翻譯內容無效：僅接受簡中、英、泰、越、日、韓、俄；每項需完整名稱（1–96 字）及說明（最多 4096 字）。繁體中文請編輯預設內容。")); return;
    }
    QJsonObject body{{"expectedVersion", version}, {"price", price}, {"name", name.normalized(QString::NormalizationForm_C).trimmed()},
                     {"description", description.normalized(QString::NormalizationForm_C)}, {"active", active}};
    if (!translations.isEmpty()) body.insert("localized", translations);
    request(Operation::Update, QStringLiteral("/admin/v1/catalog/") + sku, "PATCH", body);
}
void AdminApi::createProduct(const QString& sku, const QString& name, const QString& kind, double price,
                             const QString& currency, bool stackable, const QString& description, bool active,
                             const QVariantMap& localized) {
    if (!writable()) return;
    if (!validSku(sku) || !validText(name, 96) || !validDescription(description) || !validPrice(price)
        || !QStringList{"theme", "skin", "effect", "item"}.contains(kind)
        || !QStringList{"coins", "gems"}.contains(currency) || ((kind == QLatin1String("item")) != stackable)) {
        fail(QStringLiteral("請檢查商品 SKU、名稱、類型、幣別與整數價格。")); return;
    }
    QJsonObject translations;
    if (!localizedPatch(localized, false, translations)) {
        fail(QStringLiteral("新增翻譯需完整名稱（1–96 字）及說明（最多 4096 字），不接受 null 或繁體中文覆寫；缺少的語言可以稍後補齊。")); return;
    }
    QJsonObject body{{"sku", sku}, {"name", name.normalized(QString::NormalizationForm_C).trimmed()}, {"kind", kind}, {"price", price},
                     {"currency", currency}, {"stackable", stackable}, {"description", description.normalized(QString::NormalizationForm_C)}, {"active", active}};
    if (!translations.isEmpty()) body.insert("localized", translations);
    request(Operation::Create, QStringLiteral("/admin/v1/catalog"), "POST", body);
}

void AdminApi::request(Operation operation, const QString& path, const QByteArray& verb,
                       const QJsonObject& body, int offset) {
    if (key_.isEmpty()) { fail(QStringLiteral("請先輸入服務位址與管理員密鑰。")); return; }
    if (busy()) { fail(QStringLiteral("已有請求執行中，請稍候。")); return; }
    if (operation != Operation::Catalog && !authenticated_) { fail(QStringLiteral("管理員權限尚未驗證。")); return; }
    QUrl url(base_.toString() + path);
    QNetworkRequest request(url);
    request.setTransferTimeout(10000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    request.setRawHeader("Authorization", "Bearer " + key_);
    request.setRawHeader("Accept", "application/json");
    requestId_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    request.setRawHeader("X-Request-Id", requestId_.toUtf8());
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    response_.clear(); failureReason_.clear(); error_.clear();
    const bool write = operation == Operation::Update || operation == Operation::Create;
    status_ = write ? QStringLiteral("正在提交商品變更…") : QStringLiteral("正在讀取服務資料…");
    QNetworkReply* reply = verb == "GET" ? network_.get(request)
        : network_.sendCustomRequest(request, verb, QJsonDocument(body).toJson(QJsonDocument::Compact));
    pending_ = reply;
    reply->setReadBufferSize(kMaxResponse + 1);
    QTimer::singleShot(10000, reply, [this, reply] {
        if (pending_ != reply) return;
        failureReason_ = QStringLiteral("請求逾時（10 秒）。");
        reply->abort();
    });
    connect(reply, &QNetworkReply::metaDataChanged, this, [this, reply] {
        if (pending_ != reply) return;
        const qint64 length = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
        if (length > kMaxResponse) { failureReason_ = QStringLiteral("回應超過 1 MiB 上限。"); reply->abort(); }
    });
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
        if (pending_ != reply) return;
        response_.append(reply->read(kMaxResponse - response_.size() + 1));
        if (response_.size() > kMaxResponse) { failureReason_ = QStringLiteral("回應超過 1 MiB 上限。"); reply->abort(); }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, operation, offset, write] {
        if (pending_ != reply) { reply->deleteLater(); return; }
        response_.append(reply->read(kMaxResponse - response_.size() + 1));
        pending_ = nullptr;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool transportError = reply->error() != QNetworkReply::NoError;
        QJsonParseError parseError{};
        const QJsonDocument json = QJsonDocument::fromJson(response_, &parseError);
        const bool validJson = parseError.error == QJsonParseError::NoError && json.isObject();
        const QJsonObject object = validJson ? json.object() : QJsonObject{};
        const QString responseId = QString::fromUtf8(reply->rawHeader("X-Request-Id"));
        if (!responseId.isEmpty() && responseId.size() <= 128) requestId_ = responseId;
        if (!failureReason_.isEmpty() || response_.size() > kMaxResponse) {
            error_ = failureReason_.isEmpty() ? QStringLiteral("回應超過大小上限。") : failureReason_;
            if (write) uncertain_ = true;
        } else if (status >= 300 && status < 400) {
            error_ = QStringLiteral("服務回傳重新導向；為保護管理員密鑰，已拒絕跟隨。");
            if (write) uncertain_ = true;
        } else if (status == 401 || status == 403) {
            error_ = QStringLiteral("管理員驗證失敗或權限不足，請重新連線。");
            clearSession(true);
        } else if (status < 200 || status >= 300 || transportError) {
            const QString detail = serverMessage(object);
            error_ = status > 0 ? QStringLiteral("HTTP %1%2").arg(status).arg(detail.isEmpty() ? QString() : QStringLiteral(" · ") + detail)
                : QStringLiteral("無法取得服務回應。請確認網址、TLS 與服務狀態。");
            if (write && (status == 0 || status >= 500 || status == 408 || status == 409)) uncertain_ = true;
        } else if (!validJson || !processResult(operation, object, offset)) {
            error_ = QStringLiteral("服務回應格式不符合管理 API 契約。");
            if (write) uncertain_ = true;
        }
        response_.clear();
        reply->deleteLater();
        if (!error_.isEmpty()) {
            status_ = authenticated_ ? QStringLiteral("操作未完成") : QStringLiteral("尚未通過權限驗證");
            if (uncertain_) error_ += QStringLiteral(" 變更可能已送達；請先重新整理並核對商品版本，不要直接重送。");
        } else {
            status_ = QStringLiteral("已驗證 · 資料已更新");
            if (write) emit mutationSucceeded(QStringLiteral("商品變更成功。請重新整理確認最新資料。"));
        }
        emit changed();
    });
    emit changed();
}

bool AdminApi::processResult(Operation operation, const QJsonObject& object, int offset) {
    if (operation == Operation::Catalog) {
        const QJsonValue list = object.value("items");
        if (!list.isArray() || list.toArray().size() > 2000) return false;
        QVariantList rows;
        for (const QJsonValue& value : list.toArray()) {
            if (!value.isObject() || !catalogItem(value.toObject())) return false;
            rows.append(normalizedCatalogItem(value.toObject()).toVariantMap());
        }
        catalog_ = rows; authenticated_ = true; uncertain_ = false;
        if (!overviewPoll_.isActive()) {
            overviewPoll_.start(); overviewExpiry_.start();
            QTimer::singleShot(0, this, &AdminApi::refreshOverview);
        }
    } else if (operation == Operation::Update || operation == Operation::Create) {
        QJsonObject item = object.value("item").toObject();
        if (!catalogItem(item)) return false;
        item = normalizedCatalogItem(item);
        bool found = false;
        for (QVariant& value : catalog_) {
            if (value.toMap().value("sku").toString() == item.value("sku").toString()) {
                value = item.toVariantMap(); found = true; break;
            }
        }
        if (!found) catalog_.append(item.toVariantMap());
    } else if (operation == Operation::Orders || operation == Operation::Audit) {
        const QString field = operation == Operation::Orders ? QStringLiteral("orders") : QStringLiteral("entries");
        if (!object.value(field).isArray() || !integer(object.value("limit"), kPageSize, kPageSize)
            || !integer(object.value("offset"), offset, offset)) return false;
        const QJsonArray rows = object.value(field).toArray();
        if (rows.size() > kPageSize) return false;
        for (const QJsonValue& value : rows) if (!value.isObject()) return false;
        if (operation == Operation::Orders) { orders_ = rows.toVariantList(); ordersOffset_ = offset; ordersNext_ = rows.size() == kPageSize && offset < 10000; }
        else { audit_ = rows.toVariantList(); auditOffset_ = offset; auditNext_ = rows.size() == kPageSize && offset < 10000; }
    } else if (operation == Operation::Profile) {
        const QJsonObject profile = object.value("profile").toObject();
        if (!profile.value("id").isString() || !profile.value("name").isString()
            || !integer(profile.value("coins"), 0, 9007199254740991.0)
            || !integer(profile.value("gems"), 0, 9007199254740991.0) || !profile.value("inventory").isArray()) return false;
        profile_ = profile.toVariantMap();
    }
    return true;
}
