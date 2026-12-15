#pragma once

#include "acp/transport.hpp"
#include "acp/types.hpp"
#include <atomic>
#include <condition_variable>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

// JSON-RPC 2.0 over a Transport, shared by both roles. Requests you send come
// back as futures (plus an optional callback). Requests and notifications the
// peer sends go to a Handler: notifications inline on the reader thread, in
// order; requests each on their own thread, so a slow handler (a prompt, a
// terminal wait) never blocks a cancel notification behind it.
namespace acp {

    using ResponseCallback = std::function<void(Response)>;

    class Endpoint {
    public:
        class Handler {
        public:
            virtual ~Handler() = default;
            // answer through Endpoint::respond/respondError with `id`, now or later
            virtual void onRequest(const json& id, const std::string& method,
                                   const json& params) = 0;
            virtual void onNotification(const std::string& method, const json& params) = 0;
            // the peer went away on its own (not via close())
            virtual void onClosed() {}
        };

        Endpoint(std::unique_ptr<Transport> transport, Handler& handler);
        ~Endpoint();
        Endpoint(const Endpoint&) = delete;
        Endpoint& operator=(const Endpoint&) = delete;

        // begin reading; separate from the constructor so the handler is fully built
        void start();
        // close the transport, join the reader, wait for in-flight handlers, fail pending requests
        void close();
        [[nodiscard]] bool isOpen() const;

        std::future<Response> request(const std::string& method, json params,
                                      ResponseCallback callback = nullptr);
        void notify(const std::string& method, json params);
        void respond(const json& id, json result);
        void respondError(const json& id, const RpcError& error);
        void respondError(const json& id, int code, const std::string& message);

        [[nodiscard]] Transport& transport() {
            return *transport_;
        }

    private:
        void readerLoop();
        void dispatch(const json& msg);
        void handleResponse(const json& msg);
        void failPending(const std::string& reason);
        void writeLine(const std::string& line);

        struct Pending {
            std::promise<Response> promise;
            ResponseCallback callback;
        };

        std::unique_ptr<Transport> transport_;
        Handler& handler_;
        std::thread reader_;
        std::mutex writeMutex_;
        std::mutex pendingMutex_;
        std::map<long long, Pending> pending_;
        long long nextId_ = 1;

        // request handlers run detached; close() waits for them to drain
        std::mutex inflightMutex_;
        std::condition_variable inflightCv_;
        int inflight_ = 0;

        std::atomic<bool> started_{false};
        std::atomic<bool> closing_{false};
        std::atomic<bool> eof_{false};
    };

} // namespace acp
