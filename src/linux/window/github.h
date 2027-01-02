#pragma once
// The window's only network use: the file on the `builds` branch of Phosphor's GitHub repository that names the newest
// version, read when the person presses a button and, unless turned off, once a day when the window opens. Nothing is
// installed.

#include <functional>
#include <string>

#include <QByteArray>
#include <QNetworkAccessManager>
#include <QString>

namespace phosphor::linux_app {

class Github {
public:
    static inline QString testServer;   // only the tests set this: "http://127.0.0.1:<port>/" in place of GitHub
    // file: a path on the builds branch. status 0: no connection.
    void Get(const QString& file, std::function<void(int status, const QByteArray& body)> done);

    struct Update {
        bool reached = false;   // GitHub answered, whatever it said
        bool ok = false;
        bool newer = false;
        QString version;   // the newest on the channel
        QString text;      // why it couldn't tell, or what there is, for Options
    };
    void CheckUpdate(bool experimental, std::function<void(const Update&)> done);

private:
    QNetworkAccessManager net_;
    bool limited_ = false;   // GitHub's API gave its hourly limit: use the plain files
};

// Reads latest-linux.json. A version that isn't newer than `current` gives ok without newer.
Github::Update ReadLatest(const QByteArray& json, const std::string& current);
// The start-up check is due: never done, a day ago, or the clock went back past the last one.
bool CheckDue(long long last, long long now);

}  // namespace phosphor::linux_app
