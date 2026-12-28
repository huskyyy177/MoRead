#include "core/UiText.h"
#include "PdfSandbox.h"

#if defined(MOREAD_HAS_PDF_STUDIO) || defined(MOREAD_DOCUMENT_RUNTIME) || defined(MOREAD_READER_SANDBOX)
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QLibraryInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>
#include <qt_windows.h>
#include <aclapi.h>
#include <userenv.h>
#include <sddl.h>
#include <array>

namespace mread {
namespace {
QString runtimeFile(const QString &name)
{
    const auto app = QCoreApplication::applicationDirPath() + QLatin1Char('/') + name;
    if (QFileInfo(app).isFile()) return app;
    // Development installations often load Qt from its SDK.
    if (name.startsWith(QStringLiteral("imageformats/")) || name.startsWith(QStringLiteral("platforms/")))
        return QLibraryInfo::path(QLibraryInfo::PluginsPath) + QLatin1Char('/') + name;
    const auto module = GetModuleHandleW(reinterpret_cast<LPCWSTR>(name.utf16()));
    wchar_t path[32768];
    const auto n = module ? GetModuleFileNameW(module, path, std::size(path)) : 0;
    return n && n < std::size(path) ? QString::fromWCharArray(path, n) : QString();
}

bool grantRuntimeAccess(const QString &folder, PSID sid)
{
    auto path = QDir::toNativeSeparators(folder).toStdWString();
    PSECURITY_DESCRIPTOR sd = nullptr;
    PACL previous = nullptr, updated = nullptr;
    if (GetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                              nullptr, nullptr, &previous, nullptr, &sd) != ERROR_SUCCESS) return false;
    const auto clean = qScopeGuard([&] { LocalFree(sd); LocalFree(updated); });
    EXPLICIT_ACCESSW entry{};
    entry.grfAccessPermissions = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
    entry.grfAccessMode = GRANT_ACCESS;
    entry.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    BuildTrusteeWithSidW(&entry.Trustee, sid);
    return SetEntriesInAclW(1, &entry, previous, &updated) == ERROR_SUCCESS &&
        SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                             nullptr, nullptr, updated, nullptr) == ERROR_SUCCESS;
}

bool confined(HANDLE child, HANDLE job, PSID sid)
{
    BOOL member = FALSE;
    HANDLE token = nullptr;
    if (!IsProcessInJob(child, job, &member) || !member ||
        !OpenProcessToken(child, TOKEN_QUERY, &token)) return false;
    const auto close = qScopeGuard([&] { CloseHandle(token); });
    DWORD returned = 0, app = 0;
    alignas(void *) BYTE buf[1024]{};
    if (!GetTokenInformation(token, TokenIsAppContainer, &app, sizeof(app), &returned) || !app ||
        !GetTokenInformation(token, TokenAppContainerSid, buf, sizeof(buf), &returned) ||
        !EqualSid(reinterpret_cast<TOKEN_APPCONTAINER_INFORMATION *>(buf)->TokenAppContainer, sid) ||
        !GetTokenInformation(token, TokenCapabilities, buf, sizeof(buf), &returned) ||
        reinterpret_cast<TOKEN_GROUPS *>(buf)->GroupCount != 0 ||
        !GetTokenInformation(token, TokenIntegrityLevel, buf, sizeof(buf), &returned)) return false;
    const auto integrity = reinterpret_cast<TOKEN_MANDATORY_LABEL *>(buf)->Label.Sid;
    return *GetSidSubAuthority(integrity, *GetSidSubAuthorityCount(integrity) - 1) <= SECURITY_MANDATORY_LOW_RID;
}
} // namespace

struct PdfSandbox::Impl {
    QTemporaryDir runtime{QDir::tempPath() + QStringLiteral("/MoRead-PDF-XXXXXX")};
    PSID sid = nullptr;
    std::wstring profile, program;
    HANDLE job = nullptr, child = nullptr;
    STARTUPINFOEXW startup{};
    QByteArray attributes;
    SECURITY_CAPABILITIES caps{};
    HANDLE pipes[3]{};
    DWORD failure = 0;
    PTP_TIMER deadline = nullptr;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION readerLimits{};

    static void CALLBACK expire(PTP_CALLBACK_INSTANCE, void *context, PTP_TIMER)
    {
        TerminateJobObject(static_cast<HANDLE>(context), PdfSandbox::deadlineExit);
    }

    ~Impl()
    {
        if (deadline) {
            SetThreadpoolTimer(deadline, nullptr, 0, 0);
            WaitForThreadpoolTimerCallbacks(deadline, TRUE);
            CloseThreadpoolTimer(deadline);
        }
        if (job) CloseHandle(job);
        if (child) {
            WaitForSingleObject(child, 500);
            CloseHandle(child);
        }
        if (startup.lpAttributeList) DeleteProcThreadAttributeList(startup.lpAttributeList);
        if (sid) {
            FreeSid(sid);
            DeleteAppContainerProfile(profile.c_str());
        }
    }

    bool prepare(PdfSandbox::Tool tool, int limitSeconds)
    {
        // A fresh profile has no network capabilities and cannot access
        // another document's private runtime.
        profile = (QStringLiteral("MoRead.Pdf.") + QUuid::createUuid().toString(QUuid::Id128)).toStdWString();
        const bool python = tool == Document || tool == Recipient;
        const auto exe = tool == Reader ? QStringLiteral("moread_reader_worker.exe") : python
            ? QStringLiteral("python.exe") : tool == Studio ? QStringLiteral("moread_pdf_worker.exe") : QStringLiteral("jre/bin/java.exe");
        program = QDir::toNativeSeparators(runtime.filePath(exe)).toStdWString();
        if (!runtime.isValid() ||
            FAILED(CreateAppContainerProfile(profile.c_str(), L"MoRead PDF", L"MoRead PDF", nullptr, 0, &sid)) ||
            !grantRuntimeAccess(runtime.path(), sid) || !QDir(runtime.path()).mkdir(QStringLiteral("imageformats"))) return false;
        if (tool == Reader) {
            // No shelf database, network backends, script engine or OCR model
            // is included in the restricted reader's private runtime.
            for (const auto part : {"moread_reader_worker.exe", "Qt6Core.dll", "Qt6Gui.dll", "Qt6Pdf.dll",
                     "Qt6Network.dll", "Qt6Xml.dll", "Qt6Svg.dll", "Qt6Sql.dll", "mupdfcpp64.dll",
                     "msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll", "vcruntime140.dll", "vcruntime140_1.dll",
                     "moread_djvu.dll", "moread_mspack.dll", "moread_mobi.dll", "moread_comics.dll", "archive.dll",
                     "platforms/qoffscreen.dll", "imageformats/qjpeg.dll", "imageformats/qwebp.dll", "imageformats/qtiff.dll"}) {
                const auto relative = QString::fromLatin1(part);
                const auto from = runtimeFile(relative);
                if (!QFileInfo(from).isFile()) {
                    if (relative.endsWith(QStringLiteral(".exe")) || relative == u"Qt6Core.dll"
                        || relative == u"Qt6Gui.dll" || relative == u"Qt6Pdf.dll") return false;
                    continue;
                }
                const auto target = runtime.filePath(relative);
                if (!QDir().mkpath(QFileInfo(target).absolutePath()) || !QFile::copy(from, target) ||
                    !grantRuntimeAccess(target, sid)) return false;
            }
        } else if (tool != Studio) {
            const QDir lib(QCoreApplication::applicationDirPath() + (python ?
                QStringLiteral("/document/runtime") : QStringLiteral("/validation")));
            QDirIterator files(lib.path(), QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
            while (files.hasNext()) {
                const auto src = files.next();
                const auto name = lib.relativeFilePath(src);
                if (tool == Validator && !name.startsWith(QStringLiteral("jre/")) && name != u"verapdf.jar" && name != u"MoReadValidate.class") continue;
                if (name.startsWith(QStringLiteral("../")) || name.contains(QStringLiteral("__pycache__"))) continue;
                const auto target = runtime.filePath(name);
                if (!QDir().mkpath(QFileInfo(target).path()) || !QFile::copy(src, target) ||
                    !grantRuntimeAccess(target, sid)) return false;
            }
        } else for (const auto part : {"moread_pdf_worker.exe", "pdfium.dll", "Qt6Core.dll", "Qt6Gui.dll",
                                "msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll", "vcruntime140.dll",
                                "vcruntime140_1.dll", "imageformats/qjpeg.dll", "imageformats/qwebp.dll",
                                "imageformats/qtiff.dll"}) {
            const auto relative = QString::fromLatin1(part);
            const auto from = runtimeFile(relative);
            if (!QFileInfo(from).isFile()) {
                if (relative.endsWith(QStringLiteral(".exe")) || relative.startsWith(QStringLiteral("Qt6")) ||
                    relative == u"pdfium.dll") return false;
                continue;
            }
            const auto target = runtime.filePath(relative);
            // CopyFile may retain the source security descriptor on Windows.
            if (!QFile::copy(from, target) || !grantRuntimeAccess(target, sid)) return false;
        }

        job = CreateJobObjectW(nullptr, nullptr);
        if (!job) return false;
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        auto &basic = limits.BasicLimitInformation;
        basic.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
            JOB_OBJECT_LIMIT_JOB_MEMORY | JOB_OBJECT_LIMIT_JOB_TIME | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
        basic.ActiveProcessLimit = 1;
        basic.PerJobUserTimeLimit.QuadPart = 300LL * 10000000;
        limits.JobMemoryLimit = SIZE_T(python || tool == Reader ? 1536 : 1024) << 20;
        if (tool == Reader || tool == Recipient) readerLimits = limits;
        JOBOBJECT_CPU_RATE_CONTROL_INFORMATION cpu{};
        cpu.ControlFlags = JOB_OBJECT_CPU_RATE_CONTROL_ENABLE | JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP;
        cpu.CpuRate = 2500;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
            !SetInformationJobObject(job, JobObjectCpuRateControlInformation, &cpu, sizeof(cpu))) return false;

        // Independent of UI event delivery, IPC traffic and CPU consumption.
        deadline = CreateThreadpoolTimer(expire, job, nullptr);
        if (!deadline) return false;
        LARGE_INTEGER relative{};
        relative.QuadPart = -10000000LL * qBound(1, limitSeconds, tool == Validator ? 100 : sessionMinutes * 60);
        FILETIME due{relative.LowPart, DWORD(relative.HighPart)};
        SetThreadpoolTimer(deadline, &due, 0, 0);

        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 3, 0, &bytes);
        if (!bytes || bytes > 65536) return false;
        attributes.resize(bytes);
        auto list = reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
        if (!InitializeProcThreadAttributeList(list, 3, 0, &bytes)) return false;
        startup.lpAttributeList = list;
        caps.AppContainerSid = sid;
        // Attach limits at creation. There is no interval in which a child
        // can start outside the job, even before the first request.
        return UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,
                                         &caps, sizeof(caps), nullptr, nullptr) &&
               UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                         &job, sizeof(job), nullptr, nullptr);
    }

    void configure(QProcess::CreateProcessArguments *args)
    {
        args->applicationName = program.c_str();
        startup.StartupInfo = *args->startupInfo;
        startup.StartupInfo.cb = sizeof(startup);
        pipes[0] = startup.StartupInfo.hStdInput;
        pipes[1] = startup.StartupInfo.hStdOutput;
        pipes[2] = startup.StartupInfo.hStdError;
        if (!(startup.StartupInfo.dwFlags & STARTF_USESTDHANDLES) ||
            !UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                       pipes, sizeof(pipes), nullptr, nullptr)) {
            failure = GetLastError() ? GetLastError() : ERROR_INVALID_HANDLE;
            // Qt has no cancel hook. An empty application name forces
            // CreateProcess to fail, without falling back to normal startup.
            args->applicationName = L"";
            args->arguments[0] = 0;
            return;
        }
        args->flags |= EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW;
        args->inheritHandles = true;
        args->startupInfo = &startup.StartupInfo;
    }
};

PdfSandbox::PdfSandbox() : d(std::make_unique<Impl>()) {}
PdfSandbox::~PdfSandbox() = default;

void PdfSandbox::terminate()
{
    if (d->job) TerminateJobObject(d->job, 1);
}

bool PdfSandbox::readerDeadline(int seconds)
{
    if (!d->deadline || !d->readerLimits.JobMemoryLimit || seconds < 0 || seconds > 610) return false;
    SetThreadpoolTimer(d->deadline, nullptr, 0, 0);
    WaitForThreadpoolTimerCallbacks(d->deadline, TRUE);
    if (!seconds) return true;
    // JOB_OBJECT_LIMIT_JOB_TIME sets a fresh budget relative to current usage.
    if (!SetInformationJobObject(d->job, JobObjectExtendedLimitInformation,
                                 &d->readerLimits, sizeof(d->readerLimits))) return false;
    LARGE_INTEGER relative{};
    relative.QuadPart = -10000000LL * seconds;
    FILETIME due{relative.LowPart, DWORD(relative.HighPart)};
    SetThreadpoolTimer(d->deadline, &due, 0, 0);
    return true;
}

bool PdfSandbox::start(QProcess &worker, QString *error, Tool tool, int limitSeconds, const QString &profile)
{
    if (!d->prepare(tool, limitSeconds)) {
        *error = uiTr("无法准备 Windows PDF 沙箱，未打开文档 (%1)").arg(GetLastError());
        return false;
    }
    const auto system = qEnvironmentVariable("SystemRoot");
    QProcessEnvironment env;
    // Windows rewrites profile and temporary directories for lowbox
    // startup. Supply the OS keys it needs, never the caller's full environment.
    for (auto key : {"SystemRoot", "SystemDrive", "windir", "USERPROFILE", "LOCALAPPDATA",
                     "APPDATA", "TEMP", "TMP", "ProgramData", "ProgramFiles"}) {
        const auto value = qEnvironmentVariable(key);
        if (!value.isEmpty()) env.insert(QString::fromLatin1(key), value);
    }
    env.insert(QStringLiteral("PATH"), system + QStringLiteral("\\System32"));
    env.insert(QStringLiteral("QT_PLUGIN_PATH"), d->runtime.path());
    if (tool == Reader) {
        LPWSTR sidText=nullptr,folder=nullptr;
        const auto release=qScopeGuard([&] { LocalFree(sidText); CoTaskMemFree(folder); });
        if (!ConvertSidToStringSidW(d->sid,&sidText) || FAILED(GetAppContainerFolderPath(sidText,&folder)) || !folder) {
            *error=uiTr("无法获取隔离进程的专用临时目录");
            return false;
        }
        const auto temp=QDir(QString::fromWCharArray(folder)).filePath(QStringLiteral("TempState"));
        env.insert(QStringLiteral("MOREAD_CONTAINER_TEMP"),QDir::toNativeSeparators(temp));
        env.insert(QStringLiteral("QT_QPA_PLATFORM"),QStringLiteral("offscreen"));
        env.insert(QStringLiteral("QT_QPA_FONTDIR"),system+QStringLiteral("\\Fonts"));
    }
    worker.setProcessEnvironment(env);
    worker.setWorkingDirectory(d->runtime.path());
    worker.setCreateProcessArgumentsModifier([this](auto *args) { d->configure(args); });
    if (tool == Reader) worker.start(d->runtime.filePath(QStringLiteral("moread_reader_worker.exe")), {});
    else if (tool == Studio) worker.start(d->runtime.filePath(QStringLiteral("moread_pdf_worker.exe")), {});
    else if (tool == Document || tool == Recipient) worker.start(d->runtime.filePath(QStringLiteral("python.exe")),
        {QStringLiteral("-I"),QStringLiteral("-B"),QStringLiteral("-X"),QStringLiteral("utf8"),
         QStringLiteral("-u"),tool == Recipient ? QStringLiteral("recipient_reader.py") : QStringLiteral("worker.py")});
    else worker.start(d->runtime.filePath(QStringLiteral("jre/bin/java.exe")),
        {QStringLiteral("-Xmx384m"), QStringLiteral("-XX:ActiveProcessorCount=2"),
         QStringLiteral("-XX:+DisableAttachMechanism"), QStringLiteral("-XX:-UsePerfData"),
         QStringLiteral("-Djava.awt.headless=true"), QStringLiteral("-cp"), QStringLiteral(".;verapdf.jar"),
         QStringLiteral("MoReadValidate"),profile});
    worker.setCreateProcessArgumentsModifier({});
    if (!worker.waitForStarted(3000) || d->failure) {
        *error = uiTr("无法启动 Windows PDF 沙箱 (%1) %2").arg(d->failure).arg(worker.errorString());
        return false;
    }
    d->child = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_DUP_HANDLE | SYNCHRONIZE,
                           FALSE, DWORD(worker.processId()));
    if (!d->child || !confined(d->child, d->job, d->sid)) {
        *error = uiTr("无法确认 PDF 沙箱权限，未发送文档 (%1)").arg(GetLastError());
        return false;
    }
    return true;
}

qint64 PdfSandbox::grantRead(const QString &path, qint64 expectedSize)
{
    if (!d->child || expectedSize <= 0 || expectedSize > 0xffffffffLL) return 0;
    const auto name = QDir::toNativeSeparators(path).toStdWString();
    HANDLE file = CreateFileW(name.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return 0;
    const auto close = qScopeGuard([&] { CloseHandle(file); });
    LARGE_INTEGER size{};
    HANDLE remote = nullptr;
    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileSizeEx(file, &size) || size.QuadPart != expectedSize ||
        !DuplicateHandle(GetCurrentProcess(), file, d->child, &remote, 0, FALSE, DUPLICATE_SAME_ACCESS)) return 0;
    return reinterpret_cast<qint64>(remote);
}
} // namespace mread

#else
namespace mread {
struct PdfSandbox::Impl {};
PdfSandbox::PdfSandbox() = default;
PdfSandbox::~PdfSandbox() = default;
bool PdfSandbox::start(QProcess &, QString *, Tool, int, const QString &) { return false; }
qint64 PdfSandbox::grantRead(const QString &, qint64) { return 0; }
bool PdfSandbox::readerDeadline(int) { return false; }
void PdfSandbox::terminate() {}
} // namespace mread
#endif
