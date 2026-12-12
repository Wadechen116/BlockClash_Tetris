#include "OpsHttp.h"
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

namespace bcs {
namespace {
const char* reasonOf(int s) {
    switch (s) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Payload Too Large";
    case 422: return "Unprocessable Entity";
    case 503: return "Service Unavailable";
    default: return "Error";
    }
}
}  // namespace

OpsHttpServer::OpsHttpServer(Handler h, qint64 maxBodyBytes, QObject* parent)
    : QObject(parent), srv_(new QTcpServer(this)), handler_(std::move(h)), maxBody_(maxBodyBytes) {
    connect(srv_, &QTcpServer::newConnection, this, [this]() {
        while (QTcpSocket* s = srv_->nextPendingConnection()) {
            QPointer<QTcpSocket> sp(s);
            QTimer::singleShot(30000, s, [s]() { s->abort(); });
            connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            auto respond = [sp](const Response& r) {
                if (!sp) return;
                QByteArray out = "HTTP/1.1 " + QByteArray::number(r.status) + ' ' + reasonOf(r.status) +
                                 "\r\nContent-Type: " + r.contentType + "\r\nContent-Length: " + QByteArray::number(r.body.size()) +
                                 "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n" + r.body;
                sp->write(out);
                sp->disconnectFromHost();
            };
            connect(s, &QTcpSocket::readyRead, s, [this, s, respond]() {
                if (s->property("done").toBool()) { s->readAll(); return; }
                QByteArray buf = s->property("buf").toByteArray() + s->readAll();
                const qsizetype hdrEnd = buf.indexOf("\r\n\r\n");
                if (hdrEnd < 0) {
                    if (buf.size() > 16384) { s->setProperty("done", true); respond({400, "text/plain", "bad request\n"}); }
                    else s->setProperty("buf", buf);
                    return;
                }
                Request req;
                const QList<QByteArray> lines = buf.left(hdrEnd).split('\n');
                const QList<QByteArray> rl = lines.value(0).trimmed().split(' ');
                if (rl.size() != 3 || !rl[2].startsWith("HTTP/1.")) { s->setProperty("done", true); respond({400, "text/plain", "bad request\n"}); return; }
                req.method = rl[0];
                req.path = rl[1];
                const qsizetype q = req.path.indexOf('?');
                if (q >= 0) req.path.truncate(q);
                for (int i = 1; i < lines.size(); ++i) {
                    const qsizetype c = lines[i].indexOf(':');
                    if (c > 0) req.headers[lines[i].left(c).trimmed().toLower()] = lines[i].mid(c + 1).trimmed();
                }
                bool ok = true;
                const qint64 len = req.headers.count("content-length") ? req.headers["content-length"].toLongLong(&ok) : 0;
                if (!ok || len < 0) { s->setProperty("done", true); respond({400, "text/plain", "bad request\n"}); return; }
                if (len > maxBody_) { s->setProperty("done", true); respond({413, "text/plain", "payload too large\n"}); return; }
                if (buf.size() - hdrEnd - 4 < len) { s->setProperty("buf", buf); return; }
                req.body = buf.mid(hdrEnd + 4, static_cast<int>(len));
                s->setProperty("done", true);
                s->setProperty("buf", QByteArray());
                handler_(req, respond);
            });
        }
    });
}

bool OpsHttpServer::listen(const QHostAddress& addr, quint16 port, QString* err) {
    if (!srv_->listen(addr, port)) { *err = srv_->errorString(); return false; }
    return true;
}
quint16 OpsHttpServer::port() const { return srv_->serverPort(); }
void OpsHttpServer::close() { srv_->close(); }

}  // namespace bcs
