#include "acp/transport.hpp"
#include "acp/log.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

namespace acp {

    namespace {
        // splits a byte stream into lines; the platform bits only supply readChunk
        class LineBuffer {
        public:
            // true when a full line was extracted
            bool next(std::string& line) {
                const auto nl = buffer_.find('\n');
                if (nl == std::string::npos) {
                    return false;
                }
                line = buffer_.substr(0, nl);
                buffer_.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                return true;
            }
            void append(const char* data, size_t n) {
                buffer_.append(data, n);
            }

        private:
            std::string buffer_;
        };
    } // namespace

} // namespace acp

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace acp {
    namespace {
        std::wstring toWide(const std::string& value) {
            if (value.empty()) {
                return {};
            }
            const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                                 static_cast<int>(value.size()), nullptr, 0);
            if (size <= 0) {
                return {};
            }
            std::wstring out(static_cast<size_t>(size), L'\0');
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                static_cast<int>(value.size()), out.data(), size);
            return out;
        }

        std::string lastError(const std::string& what) {
            const DWORD code = GetLastError();
            LPWSTR buffer = nullptr;
            const DWORD size =
                FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                   FORMAT_MESSAGE_IGNORE_INSERTS,
                               nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
            std::string detail;
            if (size > 0 && buffer) {
                const int utf8Size = WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(size),
                                                         nullptr, 0, nullptr, nullptr);
                detail.resize(static_cast<size_t>(utf8Size));
                if (utf8Size > 0) {
                    WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(size), detail.data(),
                                        utf8Size, nullptr, nullptr);
                }
                LocalFree(buffer);
                while (!detail.empty() && (detail.back() == '\r' || detail.back() == '\n')) {
                    detail.pop_back();
                }
            }
            return what + " (" + std::to_string(code) + ")" + (detail.empty() ? "" : ": " + detail);
        }

        std::wstring quoteArg(const std::wstring& value) {
            if (!value.empty() && value.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
                return value;
            }
            std::wstring out = L"\"";
            size_t backslashes = 0;
            for (wchar_t c : value) {
                if (c == L'\\') {
                    ++backslashes;
                } else if (c == L'\"') {
                    out.append(backslashes * 2 + 1, L'\\');
                    out += c;
                    backslashes = 0;
                } else {
                    out.append(backslashes, L'\\');
                    out += c;
                    backslashes = 0;
                }
            }
            out.append(backslashes * 2, L'\\');
            out += L'\"';
            return out;
        }

        bool isBatchFile(const std::wstring& path) {
            if (path.size() < 4) {
                return false;
            }
            const std::wstring extension = path.substr(path.size() - 4);
            return CompareStringOrdinal(extension.c_str(), static_cast<int>(extension.size()),
                                        L".cmd", 4, TRUE) == CSTR_EQUAL ||
                   CompareStringOrdinal(extension.c_str(), static_cast<int>(extension.size()),
                                        L".bat", 4, TRUE) == CSTR_EQUAL;
        }

        std::wstring commandInterpreter() {
            wchar_t value[32768];
            const DWORD size = GetEnvironmentVariableW(L"ComSpec", value, 32768);
            return size > 0 && size < 32768 ? std::wstring(value, size) : L"cmd.exe";
        }

        std::wstring environmentName(const std::wstring& entry) {
            const size_t first = entry.find(L'=');
            const size_t equals = first == 0 ? entry.find(L'=', 1) : first;
            return equals == std::wstring::npos ? entry : entry.substr(0, equals);
        }

        bool sameName(const std::wstring& left, const std::wstring& right) {
            return CompareStringOrdinal(left.c_str(), static_cast<int>(left.size()), right.c_str(),
                                        static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
        }

        std::vector<wchar_t> buildEnvironment(const SpawnOptions& options) {
            std::vector<std::pair<std::wstring, std::wstring>> overrides;
            overrides.reserve(options.env.size());
            for (const auto& [name, value] : options.env) {
                overrides.emplace_back(toWide(name), toWide(value));
            }
            std::vector<std::wstring> dropped;
            dropped.reserve(options.dropEnv.size());
            for (const auto& name : options.dropEnv) {
                dropped.push_back(toWide(name));
            }

            std::vector<std::wstring> entries;
            if (LPWCH inherited = GetEnvironmentStringsW()) {
                for (const wchar_t* p = inherited; *p;) {
                    std::wstring entry(p);
                    p += entry.size() + 1;
                    const std::wstring name = environmentName(entry);
                    const bool overridden =
                        std::any_of(overrides.begin(), overrides.end(), [&name](const auto& item) {
                            return sameName(item.first, name);
                        });
                    const bool removed =
                        std::any_of(dropped.begin(), dropped.end(),
                                    [&name](const auto& item) { return sameName(item, name); });
                    if (!overridden && !removed) {
                        entries.push_back(std::move(entry));
                    }
                }
                FreeEnvironmentStringsW(inherited);
            }
            for (const auto& [name, value] : overrides) {
                entries.push_back(name + L"=" + value);
            }
            std::sort(entries.begin(), entries.end(),
                      [](const std::wstring& left, const std::wstring& right) {
                          return CompareStringOrdinal(left.c_str(), static_cast<int>(left.size()),
                                                      right.c_str(), static_cast<int>(right.size()),
                                                      TRUE) == CSTR_LESS_THAN;
                      });
            std::vector<wchar_t> block;
            for (const auto& entry : entries) {
                block.insert(block.end(), entry.begin(), entry.end());
                block.push_back(L'\0');
            }
            block.push_back(L'\0');
            return block;
        }

        void closeHandle(HANDLE& handle) {
            if (handle) {
                CloseHandle(handle);
                handle = nullptr;
            }
        }

        // read handle + write handle. ReadFile on a pipe cannot be interrupted, so
        // close() cancels it with CancelSynchronousIo on the reader thread
        class HandleTransport : public Transport {
        public:
            HandleTransport(HANDLE in, HANDLE out, bool own) : in_(in), out_(out), own_(own) {}
            ~HandleTransport() override {
                HandleTransport::close();
            }

            bool readLine(std::string& line) override {
                char chunk[8192];
                while (!closed_) {
                    if (lines_.next(line)) {
                        return true;
                    }
                    if (!readerThread_) { // a real handle: GetCurrentThread() is a pseudo one
                        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(),
                                        GetCurrentProcess(), &readerThread_, 0, FALSE,
                                        DUPLICATE_SAME_ACCESS);
                    }
                    DWORD read = 0;
                    if (!ReadFile(in_, chunk, sizeof(chunk), &read, nullptr) || read == 0) {
                        return false;
                    }
                    lines_.append(chunk, static_cast<size_t>(read));
                }
                return false;
            }

            bool writeLine(const std::string& line) override {
                const std::string data = line + "\n";
                std::lock_guard lock(writeMutex_);
                if (closed_ || !out_) {
                    return false;
                }
                size_t written = 0;
                while (written < data.size()) {
                    DWORD count = 0;
                    const DWORD requested = static_cast<DWORD>(
                        std::min<size_t>(data.size() - written, static_cast<size_t>(MAXDWORD)));
                    if (!WriteFile(out_, data.data() + written, requested, &count, nullptr) ||
                        count == 0) {
                        log(LogLevel::Warn, lastError("write failed"));
                        return false;
                    }
                    written += count;
                }
                return true;
            }

            void close() override {
                if (closed_.exchange(true)) {
                    return;
                }
                if (readerThread_) {
                    CancelSynchronousIo(readerThread_);
                    closeHandle(readerThread_);
                }
                std::lock_guard lock(writeMutex_);
                if (own_) {
                    closeHandle(in_);
                    closeHandle(out_);
                }
            }

            bool isOpen() const override {
                return !closed_;
            }

        protected:
            HANDLE in_ = nullptr;
            HANDLE out_ = nullptr;
            bool own_ = true;
            LineBuffer lines_;
            std::mutex writeMutex_;
            std::atomic<bool> closed_{false};
            HANDLE readerThread_ = nullptr;
        };

        class WinProcessTransport : public ProcessTransport {
        public:
            WinProcessTransport(HANDLE in, HANDLE out, HANDLE err, HANDLE process, HANDLE job,
                                long long pid, std::function<void(const std::string&)> onStderr)
                : io_(out, in, true), errIo_(err, nullptr, true), process_(process), job_(job),
                  pid_(pid) {
                if (onStderr) {
                    errReader_ = std::thread([this, onStderr = std::move(onStderr)] {
                        std::string line;
                        while (errIo_.readLine(line)) {
                            if (!line.empty()) {
                                onStderr(line);
                            }
                        }
                    });
                }
            }
            ~WinProcessTransport() override {
                WinProcessTransport::stop();
            }

            bool readLine(std::string& line) override {
                return io_.readLine(line);
            }
            bool writeLine(const std::string& line) override {
                return io_.writeLine(line);
            }
            bool isOpen() const override {
                return io_.isOpen();
            }

            void stopImpl() {
                if (stopping_.exchange(true)) {
                    return;
                }
                if (job_) {
                    TerminateJobObject(job_, 1);
                } else if (process_) {
                    TerminateProcess(process_, 1);
                }
                if (process_) {
                    WaitForSingleObject(process_, 1000);
                }
                io_.close();
                errIo_.close();
                if (errReader_.joinable()) {
                    errReader_.join();
                }
                closeHandle(process_);
                closeHandle(job_);
                log(LogLevel::Info, "agent stopped (pid " + std::to_string(pid_) + ")");
            }

            bool exited() const {
                return process_ == nullptr || WaitForSingleObject(process_, 0) == WAIT_OBJECT_0;
            }

            HandleTransport io_;
            HandleTransport errIo_;
            HANDLE process_ = nullptr;
            HANDLE job_ = nullptr;
            long long pid_ = -1;
            std::thread errReader_;
            std::atomic<bool> stopping_{false};
        };
    } // namespace

    std::unique_ptr<Transport> stdioTransport() {
        return std::make_unique<HandleTransport>(GetStdHandle(STD_INPUT_HANDLE),
                                                 GetStdHandle(STD_OUTPUT_HANDLE), false);
    }

    std::pair<std::unique_ptr<Transport>, std::unique_ptr<Transport>> pipePair() {
        HANDLE aRead = nullptr, aWrite = nullptr, bRead = nullptr, bWrite = nullptr;
        if (!CreatePipe(&aRead, &aWrite, nullptr, 0) || !CreatePipe(&bRead, &bWrite, nullptr, 0)) {
            closeHandle(aRead);
            closeHandle(aWrite);
            closeHandle(bRead);
            closeHandle(bWrite);
            return {nullptr, nullptr};
        }
        return {std::make_unique<HandleTransport>(aRead, bWrite, true),
                std::make_unique<HandleTransport>(bRead, aWrite, true)};
    }

    std::pair<std::unique_ptr<ProcessTransport>, std::string>
    ProcessTransport::spawn(const std::vector<std::string>& argv, const SpawnOptions& options) {
        if (argv.empty()) {
            return {nullptr, "No agent command configured"};
        }

        SECURITY_ATTRIBUTES inheritable{sizeof(inheritable), nullptr, TRUE};
        HANDLE childStdin = nullptr, childStdout = nullptr, childStderr = nullptr;
        HANDLE parentStdin = nullptr, parentStdout = nullptr, parentStderr = nullptr;
        const auto cleanup = [&] {
            closeHandle(childStdin);
            closeHandle(childStdout);
            closeHandle(childStderr);
            closeHandle(parentStdin);
            closeHandle(parentStdout);
            closeHandle(parentStderr);
        };
        if (!CreatePipe(&childStdin, &parentStdin, &inheritable, 0) ||
            !CreatePipe(&parentStdout, &childStdout, &inheritable, 0) ||
            !CreatePipe(&parentStderr, &childStderr, &inheritable, 0) ||
            !SetHandleInformation(parentStdin, HANDLE_FLAG_INHERIT, 0) ||
            !SetHandleInformation(parentStdout, HANDLE_FLAG_INHERIT, 0) ||
            !SetHandleInformation(parentStderr, HANDLE_FLAG_INHERIT, 0)) {
            const std::string error = lastError("Failed to create agent pipes");
            cleanup();
            return {nullptr, error};
        }

        std::vector<std::wstring> wideArgs;
        wideArgs.reserve(argv.size());
        for (const auto& arg : argv) {
            const std::wstring wide = toWide(arg);
            if (wide.empty() && !arg.empty()) {
                cleanup();
                return {nullptr, "Agent command contains invalid UTF-8"};
            }
            wideArgs.push_back(wide);
        }
        std::wstring commandLine;
        std::wstring application;
        if (isBatchFile(wideArgs.front())) {
            application = commandInterpreter();
            commandLine = quoteArg(application) + L" /d /s /c \"";
            bool first = true;
            for (const auto& arg : wideArgs) {
                if (!first) {
                    commandLine += L' ';
                }
                commandLine += quoteArg(arg);
                first = false;
            }
            commandLine += L'\"';
        } else {
            for (const auto& arg : wideArgs) {
                if (!commandLine.empty()) {
                    commandLine += L' ';
                }
                commandLine += quoteArg(arg);
            }
        }
        const std::wstring cwd = toWide(options.cwd);
        if (cwd.empty() && !options.cwd.empty()) {
            cleanup();
            return {nullptr, "Agent working directory contains invalid UTF-8"};
        }
        std::vector<wchar_t> environment = buildEnvironment(options);

        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = childStdin;
        startup.hStdOutput = childStdout;
        startup.hStdError = childStderr;
        PROCESS_INFORMATION process{};
        DWORD creationFlags = CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW; // a core has no console: a child would open its own window
        if (options.newProcessGroup) {
            creationFlags |= CREATE_NEW_PROCESS_GROUP;
        }
        if (!CreateProcessW(application.empty() ? nullptr : application.c_str(), commandLine.data(),
                            nullptr, nullptr, TRUE, creationFlags, environment.data(),
                            cwd.empty() ? nullptr : cwd.c_str(), &startup, &process)) {
            const std::string error = lastError("Failed to launch agent");
            cleanup();
            return {nullptr, error};
        }
        closeHandle(childStdin);
        closeHandle(childStdout);
        closeHandle(childStderr);
        CloseHandle(process.hThread);

        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job ||
            !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits,
                                     sizeof(limits)) ||
            !AssignProcessToJobObject(job, process.hProcess)) {
            const std::string error = lastError("Failed to create agent job");
            if (job) {
                CloseHandle(job);
            }
            TerminateProcess(process.hProcess, 1);
            CloseHandle(process.hProcess);
            cleanup();
            return {nullptr, error};
        }

        auto pid = static_cast<long long>(process.dwProcessId);
        log(LogLevel::Info, "agent spawned (pid " + std::to_string(pid) + "): " + argv[0]);
        return {std::unique_ptr<ProcessTransport>(
                    new WinProcessTransport(parentStdin, parentStdout, parentStderr,
                                            process.hProcess, job, pid, options.onStderr)),
                ""};
    }

    void ProcessTransport::stop() {
        static_cast<WinProcessTransport*>(this)->stopImpl();
    }
    void ProcessTransport::close() {
        stop();
    }
    long long ProcessTransport::pid() const {
        return static_cast<const WinProcessTransport*>(this)->pid_;
    }
    bool ProcessTransport::processExited() const {
        return static_cast<const WinProcessTransport*>(this)->exited();
    }

} // namespace acp

#else

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

extern char** environ;

namespace acp {
    namespace {
        // close-on-exec, so a child spawned elsewhere in the host (an ssh tunnel, a
        // pg_dump) cannot hold these open and keep the other end from seeing EOF
        bool cloexecPipe(int fds[2]) {
#if defined(__linux__)
            return pipe2(fds, O_CLOEXEC) == 0;
#else
            // no pipe2 on macOS; POSIX_SPAWN_CLOEXEC_DEFAULT covers our own spawns
            if (pipe(fds) != 0) {
                return false;
            }
            fcntl(fds[0], F_SETFD, FD_CLOEXEC);
            fcntl(fds[1], F_SETFD, FD_CLOEXEC);
            return true;
#endif
        }

        // read fd + write fd. readLine polls with a timeout rather than blocking in
        // read(): another process holding the pipe would keep read() from returning
        // and close() would hang
        class FdTransport : public Transport {
        public:
            FdTransport(int in, int out, bool own) : in_(in), out_(out), own_(own) {}
            ~FdTransport() override {
                FdTransport::close();
                closeIn(); // no reader ever saw the close; it has been joined by now
            }

            // in_ belongs to the reader thread: close() only flags it and the reader
            // closes it on its way out. closing it under a blocked poll/read would race,
            // and the fd number could be reused under the reader
            bool readLine(std::string& line) override {
                char chunk[8192];
                while (!closed_) {
                    if (lines_.next(line)) {
                        return true;
                    }
                    pollfd pfd{in_, POLLIN, 0};
                    const int ready = poll(&pfd, 1, 100);
                    if (ready == 0) {
                        continue;
                    }
                    if (ready < 0) {
                        if (errno == EINTR) {
                            continue;
                        }
                        return false;
                    }
                    const ssize_t n = read(in_, chunk, sizeof(chunk));
                    if (n <= 0) {
                        return false;
                    }
                    lines_.append(chunk, static_cast<size_t>(n));
                }
                closeIn();
                return false;
            }

            bool writeLine(const std::string& line) override {
                const std::string data = line + "\n";
                std::lock_guard lock(writeMutex_);
                if (closed_ || out_ < 0) {
                    return false;
                }
                size_t written = 0;
                while (written < data.size()) {
                    const ssize_t n = write(out_, data.data() + written, data.size() - written);
                    if (n <= 0) {
                        if (errno == EINTR) {
                            continue;
                        }
                        log(LogLevel::Warn, std::string("write failed: ") + std::strerror(errno));
                        return false;
                    }
                    written += static_cast<size_t>(n);
                }
                return true;
            }

            void close() override {
                if (closed_.exchange(true)) {
                    return;
                }
                // writers hold the same lock, so out_ can go now (the peer sees EOF);
                // the reader stops within one poll and closes in_ itself
                std::lock_guard lock(writeMutex_);
                if (own_ && out_ >= 0) {
                    ::close(out_);
                }
                out_ = -1;
            }

            bool isOpen() const override {
                return !closed_;
            }

        protected:
            // reader thread only (or the destructor, after the reader is joined)
            void closeIn() {
                if (own_ && in_ >= 0) {
                    ::close(in_);
                }
                in_ = -1;
            }

            int in_ = -1;
            int out_ = -1;
            bool own_ = true;
            LineBuffer lines_;
            std::mutex writeMutex_;
            std::atomic<bool> closed_{false};
        };

        class PosixProcessTransport : public ProcessTransport {
        public:
            PosixProcessTransport(int in, int out, int err, pid_t pid,
                                  std::function<void(const std::string&)> onStderr)
                : io_(out, in, true), errIo_(err, -1, true), pid_(pid) {
                if (onStderr) {
                    errReader_ = std::thread([this, onStderr = std::move(onStderr)] {
                        std::string line;
                        while (errIo_.readLine(line)) {
                            if (!line.empty()) {
                                onStderr(line);
                            }
                        }
                    });
                }
            }
            ~PosixProcessTransport() override {
                PosixProcessTransport::stop();
            }

            bool readLine(std::string& line) override {
                return io_.readLine(line);
            }
            bool writeLine(const std::string& line) override {
                return io_.writeLine(line);
            }
            bool isOpen() const override {
                return io_.isOpen();
            }

            void stopImpl() {
                if (stopping_.exchange(true)) {
                    return;
                }
                if (pid_ > 0) {
                    kill(-pid_, SIGTERM); // whole group, so the node grandchild goes too
                    kill(pid_, SIGTERM);
                    int status = 0;
                    for (int i = 0; i < 20; ++i) {
                        if (waitpid(pid_, &status, WNOHANG) != 0) {
                            break;
                        }
                        usleep(50 * 1000);
                    }
                    if (kill(pid_, 0) == 0) {
                        kill(-pid_, SIGKILL);
                        kill(pid_, SIGKILL);
                        waitpid(pid_, &status, 0);
                    }
                    log(LogLevel::Info, "agent stopped (pid " + std::to_string(pid_) + ")");
                    exited_ = true;
                }
                io_.close();
                errIo_.close(); // unblocks the stderr reader within one poll
                if (errReader_.joinable()) {
                    errReader_.join();
                }
            }

            bool exited() const {
                if (exited_ || pid_ <= 0) {
                    return true;
                }
                int status = 0;
                if (waitpid(pid_, &status, WNOHANG) == pid_) {
                    exited_ = true;
                }
                return exited_;
            }

            FdTransport io_;
            FdTransport errIo_;
            pid_t pid_ = -1;
            std::thread errReader_;
            std::atomic<bool> stopping_{false};
            mutable std::atomic<bool> exited_{false};
        };
    } // namespace

    std::unique_ptr<Transport> stdioTransport() {
        return std::make_unique<FdTransport>(STDIN_FILENO, STDOUT_FILENO, false);
    }

    std::pair<std::unique_ptr<Transport>, std::unique_ptr<Transport>> pipePair() {
        int a[2] = {-1, -1}, b[2] = {-1, -1};
        if (!cloexecPipe(a) || !cloexecPipe(b)) {
            for (int fd : {a[0], a[1], b[0], b[1]}) {
                if (fd >= 0) {
                    ::close(fd);
                }
            }
            return {nullptr, nullptr};
        }
        return {std::make_unique<FdTransport>(a[0], b[1], true),
                std::make_unique<FdTransport>(b[0], a[1], true)};
    }

    std::pair<std::unique_ptr<ProcessTransport>, std::string>
    ProcessTransport::spawn(const std::vector<std::string>& argv, const SpawnOptions& options) {
        if (argv.empty()) {
            return {nullptr, "No agent command configured"};
        }

        signal(SIGPIPE, SIG_IGN); // dead agent stdin → EPIPE, not process exit

        int inPipe[2] = {-1, -1}, outPipe[2] = {-1, -1}, errPipe[2] = {-1, -1};
        if (!cloexecPipe(inPipe) || !cloexecPipe(outPipe) || !cloexecPipe(errPipe)) {
            for (int fd : {inPipe[0], inPipe[1], outPipe[0], outPipe[1], errPipe[0], errPipe[1]}) {
                if (fd >= 0) {
                    ::close(fd);
                }
            }
            return {nullptr, "Failed to create pipes"};
        }

        std::vector<std::string> wrapped; // glibc before 2.29 has no addchdir: a shell changes folder, then execs
#if defined(__GLIBC__) && (__GLIBC__ == 2 && __GLIBC_MINOR__ < 29)
        const bool shellChdir = !options.cwd.empty();
        if (shellChdir) {
            wrapped = {"/bin/sh", "-c", "cd \"$0\" && exec \"$@\"", options.cwd};
            wrapped.insert(wrapped.end(), argv.begin(), argv.end());
        }
#else
        const bool shellChdir = false;
#endif
        const std::vector<std::string>& launch = shellChdir ? wrapped : argv;
        std::vector<const char*> cargv;
        cargv.reserve(launch.size() + 1);
        for (const auto& a : launch) {
            cargv.push_back(a.c_str());
        }
        cargv.push_back(nullptr);

        std::vector<std::string> envStrings;
        for (char** e = environ; *e; ++e) {
            std::string var(*e);
            const std::string name = var.substr(0, var.find('='));
            const bool overridden = std::any_of(options.env.begin(), options.env.end(),
                                                [&](const auto& kv) { return kv.first == name; });
            const bool dropped = std::find(options.dropEnv.begin(), options.dropEnv.end(), name) !=
                                 options.dropEnv.end();
            if (!overridden && !dropped) {
                envStrings.push_back(std::move(var));
            }
        }
        for (const auto& [name, value] : options.env) {
            envStrings.push_back(name + "=" + value);
        }
        std::vector<const char*> envp;
        for (const auto& s : envStrings) {
            envp.push_back(s.c_str());
        }
        envp.push_back(nullptr);

        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, inPipe[0], STDIN_FILENO);
        posix_spawn_file_actions_adddup2(&actions, outPipe[1], STDOUT_FILENO);
        posix_spawn_file_actions_adddup2(&actions, errPipe[1], STDERR_FILENO);
        posix_spawn_file_actions_addclose(&actions, inPipe[1]);
        posix_spawn_file_actions_addclose(&actions, outPipe[0]);
        posix_spawn_file_actions_addclose(&actions, errPipe[0]);
// ios has no addchdir (and no child processes); android has it from api 34
#if !(defined(__APPLE__) && TARGET_OS_IPHONE) && !(defined(__ANDROID__) && __ANDROID_API__ < 34) && !(defined(__GLIBC__) && (__GLIBC__ == 2 && __GLIBC_MINOR__ < 29))
        if (!options.cwd.empty() && !shellChdir) {
            posix_spawn_file_actions_addchdir_np(&actions, options.cwd.c_str());
        }
#endif

        posix_spawnattr_t attr;
        posix_spawnattr_init(&attr);
        short flags = 0;
#if defined(__APPLE__)
        // only the dup2'd stdio survives: the agent must not inherit the host's
        // other pipes and sockets. linux relies on the pipes being O_CLOEXEC
        flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
        if (options.newProcessGroup) {
            flags |= POSIX_SPAWN_SETPGROUP;
            posix_spawnattr_setpgroup(&attr, 0);
        }
        posix_spawnattr_setflags(&attr, flags);

        pid_t pid = -1;
        const int rc =
            posix_spawnp(&pid, cargv[0], &actions, &attr, const_cast<char* const*>(cargv.data()),
                         const_cast<char* const*>(envp.data()));
        posix_spawn_file_actions_destroy(&actions);
        posix_spawnattr_destroy(&attr);

        ::close(inPipe[0]);
        ::close(outPipe[1]);
        ::close(errPipe[1]);

        if (rc != 0) {
            ::close(inPipe[1]);
            ::close(outPipe[0]);
            ::close(errPipe[0]);
            return {nullptr, std::string("Failed to launch agent: ") + std::strerror(rc)};
        }

        log(LogLevel::Info, "agent spawned (pid " + std::to_string(pid) + "): " + argv[0]);
        return {std::unique_ptr<ProcessTransport>(new PosixProcessTransport(
                    inPipe[1], outPipe[0], errPipe[0], pid, options.onStderr)),
                ""};
    }

    void ProcessTransport::stop() {
        static_cast<PosixProcessTransport*>(this)->stopImpl();
    }
    void ProcessTransport::close() {
        stop();
    }
    long long ProcessTransport::pid() const {
        return static_cast<const PosixProcessTransport*>(this)->pid_;
    }
    bool ProcessTransport::processExited() const {
        return static_cast<const PosixProcessTransport*>(this)->exited();
    }

} // namespace acp

#endif
