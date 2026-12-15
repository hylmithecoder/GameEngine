#pragma once

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Newline-delimited byte streams that carry JSON-RPC. Endpoint (jsonrpc.hpp)
// reads and writes lines; where they go is the transport's business: a child
// process, this process's own stdio, or a pipe pair inside one process.
namespace acp {

    class Transport {
    public:
        virtual ~Transport() = default;
        // blocks for the next line; false once closed or at EOF
        virtual bool readLine(std::string& line) = 0;
        virtual bool writeLine(const std::string& line) = 0;
        // unblocks readLine and releases the descriptors; idempotent
        virtual void close() = 0;
        [[nodiscard]] virtual bool isOpen() const = 0;
    };

    // this process's stdin/stdout: what an agent serves over
    std::unique_ptr<Transport> stdioTransport();

    // two transports wired to each other, for in-process client ↔ agent
    std::pair<std::unique_ptr<Transport>, std::unique_ptr<Transport>> pipePair();

    struct SpawnOptions {
        std::string cwd;
        // added to (or replacing) the inherited environment
        std::vector<std::pair<std::string, std::string>> env;
        // inherited variables to drop, e.g. CLAUDECODE so claude does not think it is nested
        std::vector<std::string> dropEnv;
        // give the agent its own process group so stop() reaches grandchildren (npx → node)
        bool newProcessGroup = true;
        // stderr lines, delivered from their own thread
        std::function<void(const std::string&)> onStderr;
    };

    // a child process's stdio: what a client talks to an agent over
    class ProcessTransport : public Transport {
    public:
        static std::pair<std::unique_ptr<ProcessTransport>, std::string>
        spawn(const std::vector<std::string>& argv, const SpawnOptions& options = {});

        // terminate the process (and its group) and close; idempotent
        void stop();
        [[nodiscard]] long long pid() const;
        [[nodiscard]] bool processExited() const;

        // close() is stop(): a client that stops reading also stops the agent
        void close() override;

    protected:
        ProcessTransport() = default;
    };

} // namespace acp
