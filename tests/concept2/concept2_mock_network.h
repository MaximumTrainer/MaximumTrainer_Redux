#ifndef CONCEPT2_MOCK_NETWORK_H
#define CONCEPT2_MOCK_NETWORK_H

// Network stand-in for Concept2 tests: records each request and answers from
// a queue of canned (status, body) responses.

#include <QBuffer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QQueue>
#include <QTimer>

class CannedReply : public QNetworkReply
{
    Q_OBJECT
public:
    CannedReply(const QNetworkRequest &request, QNetworkAccessManager::Operation operation,
                int httpStatus, const QByteArray &body, QObject *parent)
        : QNetworkReply(parent), m_body(body)
    {
        setRequest(request);
        setUrl(request.url());
        setOperation(operation);
        if (httpStatus > 0)
            setAttribute(QNetworkRequest::HttpStatusCodeAttribute, httpStatus);
        else
            setError(QNetworkReply::ConnectionRefusedError, QStringLiteral("refused"));
        open(QIODevice::ReadOnly);
        setFinished(true);
        QTimer::singleShot(0, this, &CannedReply::finished);
    }

    qint64 bytesAvailable() const override { return m_body.size() - m_offset + QIODevice::bytesAvailable(); }
    bool isSequential() const override { return true; }
    void abort() override {}

protected:
    qint64 readData(char *data, qint64 maxSize) override
    {
        const qint64 count = qMin(maxSize, qint64(m_body.size()) - m_offset);
        if (count <= 0)
            return -1;
        memcpy(data, m_body.constData() + m_offset, size_t(count));
        m_offset += count;
        return count;
    }

private:
    QByteArray m_body;
    qint64 m_offset = 0;
};

class Concept2MockNetwork : public QNetworkAccessManager
{
    Q_OBJECT
public:
    struct Sent
    {
        QNetworkAccessManager::Operation operation;
        QNetworkRequest request;
        QByteArray body;
    };

    QList<Sent> sent;
    QQueue<QPair<int, QByteArray>> responses;

    void respond(int status, const QByteArray &body = QByteArray()) { responses.enqueue({status, body}); }

protected:
    QNetworkReply *createRequest(Operation operation, const QNetworkRequest &request,
                                 QIODevice *outgoingData) override
    {
        sent.append({operation, request, outgoingData ? outgoingData->readAll() : QByteArray()});
        const auto response = responses.isEmpty() ? qMakePair(500, QByteArray()) : responses.dequeue();
        return new CannedReply(request, operation, response.first, response.second, this);
    }
};

#endif // CONCEPT2_MOCK_NETWORK_H
