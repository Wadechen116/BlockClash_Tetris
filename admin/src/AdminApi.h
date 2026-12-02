#pragma once

#include <QObject>
#include <QJsonObject>
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QUrl>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class QNetworkReply;

// Operator credentials and datasets are session-only. There is no QSettings or web view.
class AdminApi : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString baseUrl READ baseUrl NOTIFY changed)
    Q_PROPERTY(bool authenticated READ authenticated NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool mutationUncertain READ mutationUncertain NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString requestId READ requestId NOTIFY changed)
    Q_PROPERTY(QVariantList catalog READ catalog NOTIFY changed)
    Q_PROPERTY(QVariantList orders READ orders NOTIFY changed)
    Q_PROPERTY(QVariantList audit READ audit NOTIFY changed)
    Q_PROPERTY(QVariantMap playerProfile READ playerProfile NOTIFY changed)
    Q_PROPERTY(int ordersOffset READ ordersOffset NOTIFY changed)
    Q_PROPERTY(int auditOffset READ auditOffset NOTIFY changed)
    Q_PROPERTY(bool ordersHasNext READ ordersHasNext NOTIFY changed)
    Q_PROPERTY(bool auditHasNext READ auditHasNext NOTIFY changed)
    Q_PROPERTY(QVariantMap overview READ overview NOTIFY overviewChanged)
    Q_PROPERTY(bool overviewFresh READ overviewFresh NOTIFY overviewChanged)
    Q_PROPERTY(bool overviewBusy READ overviewBusy NOTIFY overviewChanged)
    Q_PROPERTY(QString overviewStatus READ overviewStatus NOTIFY overviewChanged)
    Q_PROPERTY(QString overviewError READ overviewError NOTIFY overviewChanged)
    Q_PROPERTY(QString overviewRequestId READ overviewRequestId NOTIFY overviewChanged)
    Q_PROPERTY(QString overviewObservedAt READ overviewObservedAt NOTIFY overviewChanged)

public:
    explicit AdminApi(QObject* parent = nullptr);
    ~AdminApi() override;
    QString baseUrl() const { return base_.toString(); }
    bool authenticated() const { return authenticated_; }
    bool busy() const { return !pending_.isNull(); }
    bool mutationUncertain() const { return uncertain_; }
    QString status() const { return status_; }
    QString error() const { return error_; }
    QString requestId() const { return requestId_; }
    QVariantList catalog() const { return catalog_; }
    QVariantList orders() const { return orders_; }
    QVariantList audit() const { return audit_; }
    QVariantMap playerProfile() const { return profile_; }
    int ordersOffset() const { return ordersOffset_; }
    int auditOffset() const { return auditOffset_; }
    bool ordersHasNext() const { return ordersNext_; }
    bool auditHasNext() const { return auditNext_; }
    QVariantMap overview() const { return overview_; }
    bool overviewFresh() const { return overviewFresh_; }
    bool overviewBusy() const { return !overviewPending_.isNull(); }
    QString overviewStatus() const { return overviewStatus_; }
    QString overviewError() const { return overviewError_; }
    QString overviewRequestId() const { return overviewRequestId_; }
    QString overviewObservedAt() const { return overviewObservedAt_; }

    Q_INVOKABLE void signIn(const QString& base, const QString& key);
    Q_INVOKABLE void signOut();
    Q_INVOKABLE void clearError();
    Q_INVOKABLE void refreshCatalog();
    Q_INVOKABLE void refreshOverview();
    Q_INVOKABLE void loadOrders(int offset = 0);
    Q_INVOKABLE void loadAudit(int offset = 0);
    Q_INVOKABLE void lookupPlayer(const QString& playerId);
    Q_INVOKABLE void updateProduct(const QString& sku, int expectedVersion,
                                   const QString& name, const QString& description,
                                   double price, bool active, const QVariantMap& localized = QVariantMap());
    Q_INVOKABLE void createProduct(const QString& sku, const QString& name,
                                   const QString& kind, double price, const QString& currency,
                                   bool stackable, const QString& description, bool active,
                                   const QVariantMap& localized = QVariantMap());

signals:
    void changed();
    void overviewChanged();
    void mutationSucceeded(const QString& message);

private:
    enum class Operation { Catalog, Orders, Audit, Profile, Update, Create };
    void request(Operation operation, const QString& path, const QByteArray& verb = "GET",
                 const QJsonObject& body = {}, int offset = 0);
    bool processResult(Operation operation, const QJsonObject& object, int offset);
    void fail(const QString& message);
    void clearSession(bool keepError = false);
    bool writable();
    static bool validPrice(double value);
    static bool validSku(const QString& value);
    static bool validText(const QString& value, int maximum, bool allowEmpty = false);
    static bool validDescription(const QString& value);
    static bool catalogItem(const QJsonObject& item);
    static bool translatedEntry(const QJsonObject& entry);
    static bool localizedPatch(const QVariantMap& localized, bool allowRemoval, QJsonObject& normalized);
    static QJsonObject normalizedCatalogItem(QJsonObject item);
    void invalidateOverview(const QString& status, const QString& error = {});
    bool applyOverview(const QJsonObject& object);

    QNetworkAccessManager network_;
    QPointer<QNetworkReply> pending_;
    QPointer<QNetworkReply> overviewPending_;
    QTimer overviewPoll_, overviewExpiry_;
    QElapsedTimer overviewAge_;
    QVariantMap overview_;
    bool overviewFresh_ = false;
    int overviewTtlSeconds_ = 30;
    QString overviewStatus_{QStringLiteral("尚未連線")};
    QString overviewError_, overviewRequestId_, overviewObservedAt_;
    QUrl base_{QStringLiteral("http://127.0.0.1:3000")};
    QByteArray key_;
    QByteArray response_;
    QString failureReason_;
    QString status_{QStringLiteral("尚未連線驗證")};
    QString error_, requestId_;
    QVariantList catalog_, orders_, audit_;
    QVariantMap profile_;
    bool authenticated_ = false, uncertain_ = false;
    int ordersOffset_ = 0, auditOffset_ = 0;
    bool ordersNext_ = false, auditNext_ = false;
};
