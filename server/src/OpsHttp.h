// Minimal HTTP/1.1 server for operations and internal service calls (separate port; bind to
// loopback/private network). One request per connection; bounded header/body sizes; 10 s timeout.
#pragma once
#include <QByteArray>
#include <QHostAddress>
#include <QObject>
#include <functional>
#include <map>

class QTcpServer;

namespace bcs {

class OpsHttpServer : public QObject {
    Q_OBJECT
public:
    struct Request { QByteArray method, path, body; std::map<QByteArray, QByteArray> headers; /* lower-case names */ };
    struct Response { int status; QByteArray contentType; QByteArray body; };
    using Respond = std::function<void(const Response&)>;
    using Handler = std::function<void(const Request&, Respond)>;  // may respond asynchronously
    OpsHttpServer(Handler h, qint64 maxBodyBytes, QObject* parent = nullptr);
    bool listen(const QHostAddress& addr, quint16 port, QString* err);
    quint16 port() const;
    void close();
private:
    QTcpServer* srv_;
    Handler handler_;
    qint64 maxBody_;
};

}  // namespace bcs
