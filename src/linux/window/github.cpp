#include "github.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>

#include <map>

#include "../../common/library.h"
#include "../../common/preset.h"
#include "../../common/version.h"
#include "../editor.h"

namespace phosphor::linux_app {
namespace {

constexpr qint64 kMaxBytes = 256 * 1024;   // every file read here is small text

QString Problem(int status) {
    if (status == 0) return "Couldn't reach GitHub. Check your internet connection.";
    if (status == 403 || status == 429) return "GitHub's hourly limit is reached. Try again in an hour.";
    return QString("GitHub answered with an error (%1). Try again later.").arg(status);
}

std::string Sha256(const QByteArray& bytes) { return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toStdString(); }

}  // namespace

bool CheckDue(long long last, long long now) { return last <= 0 || now < last || now - last >= 24 * 60 * 60; }

void Github::Get(const QString& file, std::function<void(int, const QByteArray&)> done) {
    const QString url = limited_ ? "https://raw.githubusercontent.com/EeK9X/Phosphor/builds/" + file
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
    u.text = u.newer ? "Version " + u.version + " is out." : QString("You have the latest version.");
    return u;
}

void Github::CheckUpdate(bool experimental, std::function<void(const Update&)> done) {
    Get("latest-linux.json", [this, experimental, done](int status, const QByteArray& body) {
        Update stable;
        if (status == 200) stable = ReadLatest(body, PHOSPHOR_VERSION_STRING);
        else stable.text = Problem(status);
        stable.reached = status != 0;
        if (status == 404) stable.text = "No version for Linux is published on this channel yet.";
        if (!experimental || (status != 200 && status != 404)) return done(stable);
        Get("latest-linux-experimental.json", [stable, done](int status, const QByteArray& body) {
            Update e = status == 200 ? ReadLatest(body, PHOSPHOR_VERSION_STRING) : Update();
            e.reached = true;
            // Experimental builds exist only while there are experimental features; one older than Stable is left over.
            if (e.ok && (!stable.ok || ComparePresetVersions(e.version.toStdString(), stable.version.toStdString()) >= 0)) return done(e);
            Update s = stable;
            if (s.ok) s.text += " No experimental features right now.";
            done(s);
        });
    });
}

void Github::CheckLibrary(std::function<void(const Library&)> done) {
    Get(kLibraryIndexFile, [this, done](int status, const QByteArray& body) {
        Library out;
        if (status != 200) {
            out.text = Problem(status);
            return done(out);
        }
        const LibraryIndex index = ParseLibraryIndex(body.toStdString());
        const LibraryState state = ReadLibraryState();
        if (index.error == LibraryError::NewerFormat) out.text = "The preset library needs a newer Phosphor.";
        else if (!index.ok()) out.text = "The preset library on GitHub isn't readable, so nothing was added.";
        else if (index.version < state.version) out.text = "The preset library on GitHub is older than the one you have.";
        if (!out.text.isEmpty()) return done(out);
        std::map<std::string, std::string> have;
        for (const LibraryEntry& e : index.presets) {
            QFile file(QString::fromStdString(PresetsDir() + "/" + kLibraryFolder + "/" + e.file));
            if (file.open(QIODevice::ReadOnly)) have[e.file] = Sha256(file.read(kMaxBytes));
        }
        const LibraryPlan plan = PlanLibrary(index, have, state);
        out.version = index.version;
        std::vector<std::pair<std::string, std::string>> todo;   // file, SHA-256
        for (const auto* list : {&plan.add, &plan.update})
            for (const LibraryEntry& e : *list) todo.emplace_back(e.file, e.sha256);
        Fetch(std::move(todo), std::move(out), done);
    });
}

// One after another: GitHub asks for it, and the files are tiny.
void Github::Fetch(std::vector<std::pair<std::string, std::string>> todo, Library result, std::function<void(const Library&)> done) {
    if (todo.empty()) {
        result.ok = true;
        return done(result);
    }
    const auto [file, sha256] = todo.back();
    todo.pop_back();
    Get(QString("presets/") + QString::fromStdString(file),
        [this, file = file, sha256 = sha256, todo = std::move(todo), result = std::move(result), done](int status, const QByteArray& body) mutable {
            const PresetRead read = ReadPreset(body.toStdString(), PHOSPHOR_VERSION_STRING);
            if (status != 200 || Sha256(body) != sha256 || !read.ok()) {
                Library failed;
                failed.text = status != 200 ? Problem(status) : "A preset didn't match its checksum, so nothing was added.";
                return done(failed);
            }
            if (!read.needsNewer) result.files.emplace_back(file, body.toStdString());
            Fetch(std::move(todo), std::move(result), done);
        });
}

}  // namespace phosphor::linux_app
