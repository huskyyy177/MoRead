#pragma once

#include <QProcess>
#include <memory>

namespace mread {
// One sandbox, identity, job and private runtime per editing session. Never
// expose the process or arbitrary handle duplication through the QML API.
class PdfSandbox final
{
public:
    PdfSandbox();
    ~PdfSandbox();
    static constexpr int sessionMinutes = 120;
    static constexpr int deadlineExit = 0x4D520001;
    enum Tool { Studio, Validator, Document, Reader, Recipient };
    bool start(QProcess &worker, QString *error, Tool tool = Studio, int limitSeconds = sessionMinutes * 60,
               const QString &profile = QStringLiteral("1b"));
    qint64 grantRead(const QString &path, qint64 expectedSize);
    // The passive reader has no fixed lifetime. Bound CPU and elapsed time
    // per operation, including opening and copying, without timing out a book
    // left open on the same page. Other sandbox tools keep their hard limits.
    bool readerDeadline(int seconds);
    void terminate();

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace mread
