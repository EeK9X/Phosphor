#include "github.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>

#include "../../common/preset.h"
#include "../../common/version.h"

namespace phosphor::linux_app {
namespace {

constexpr qint64 kMaxBytes = 256 * 1024;   // the file is small text

QString Problem(int status) {
    if (status == 0) return "Couldn't reach GitHub. Check your internet connection.";
    if (status == 403 || status == 429) return "GitHub's hourly limit is reached. Try again in an hour.";
    return QString("GitHub answered with an error (%1). Try again later.").arg(status);
}

}  // namespace

bool CheckDue(long long last, long long now) { return last <= 0 || now < last || now - last >= 24 * 60 * 60; }

void Github::Get(const QString& file, std::function<void(int, const QByteArray&)> done) {
    const QString url = !testServer.isEmpty() ? testServer + file
                        : limited_ ? "https://raw.githubusercontent.com/EeK9X/Phosphor/builds/" + file
                                 : "https://api.github.com/repos/EeK9X/Phosphor/contents/" + file + "?ref=builds";
    QNetworkRequest request{QUrl(url)};
    request.setHeader(QNetworkRequest::UserAgentHeader, "Phosphor");
    if (!limited_) request.setRawHeader("Accept", "application/vnd.github.raw+json");
    request.setTransferTimeout(15000);
    QNetworkReply* reply = net_.get(request);
    QObject::connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 got, qint64) {
        if (got > kMaxBytes) reply->abort();
    });
    QObject::connect(reply, &QNetworkReply::finished, reply, [this, reply, file, done = std::move(done)] {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (!limited_ && (status == 403 || status == 429)) {
            limited_ = true;
            Get(file, done);
            return;
        }
        const bool whole = reply->error() == QNetworkReply::NoError || status >= 400;
        done(whole ? status : 0, whole ? reply->readAll() : QByteArray());
    });
}

Github::Update ReadLatest(const QByteArray& json, const std::string& current) {
    Github::Update u;
    u.version = QJsonDocument::fromJson(json).object().value("version").toString();
    static const QRegularExpression version("^\\d+(\\.\\d+){1,3}$");
    if (!version.match(u.version).hasMatch()) {
        u.version.clear();
        u.text = "The update information on GitHub isn't readable. Try again later.";
        return u;
    }
    u.ok = true;
    u.newer = ComparePresetVersions(u.version.toStdString(), current) > 0;
    u.text = u.newer ? "Version " + u.version + " is on the Games tab" : QString("You have the latest version");
    return u;
}

void Github::CheckUpdate(bool experimental, std::function<void(const Update&)> done) {
    Get("latest-linux.json", [experimental, done](int status, const QByteArray& body) {
        Update u;
        if (status == 200) u = ReadLatest(body, PHOSPHOR_VERSION_STRING);
        else u.text = status == 404 ? QString("No version for Linux is published yet.") : Problem(status);
        u.reached = status != 0;
        if (u.ok && !u.newer && experimental) u.text = "No experimental features right now";   // no such Linux builds yet
        done(u);
    });
}

}  // namespace phosphor::linux_app
