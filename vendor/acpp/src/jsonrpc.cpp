#include "acp/jsonrpc.hpp"
#include "acp/log.hpp"

#include <algorithm>

namespace acp {

    namespace {
        Response closedResponse(const std::string& reason) {
            Response r;
            r.error = RpcError{-32000, reason, json()};
            return r;
        }
    } // namespace

    Endpoint::Endpoint(std::unique_ptr<Transport> transport, Handler& handler)
        : transport_(std::move(transport)), handler_(handler) {}

    Endpoint::~Endpoint() {
        close();
    }

    void Endpoint::start() {
        if (started_.exchange(true)) {
            return;
        }
        reader_ = std::thread([this] { readerLoop(); });
    }

    bool Endpoint::isOpen() const {
        return transport_ && transport_->isOpen() && !eof_;
    }

    void Endpoint::close() {
        if (closing_.exchange(true)) {
            return;
        }
        if (transport_) {
            transport_->close();
        }
        if (reader_.joinable()) {
            reader_.join();
        }
        // a handler may be blocked on a reply from the peer: fail those first
        failPending("connection closed");
        {
            std::unique_lock lock(inflightMutex_);
            inflightCv_.wait(lock, [this] { return inflight_ == 0; });
        }
        failPending("connection closed");
    }

    std::future<Response> Endpoint::request(const std::string& method, json params,
                                            ResponseCallback callback) {
        std::promise<Response> promise;
        std::future<Response> future = promise.get_future();
        long long id = 0;
        {
            std::lock_guard lock(pendingMutex_);
            id = nextId_++;
            pending_[id] = Pending{std::move(promise), std::move(callback)};
        }
        if (!isOpen()) {
            failPending("connection is not open");
            return future;
        }
        writeLine(
            json{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}}.dump());
        return future;
    }

    void Endpoint::notify(const std::string& method, json params) {
        writeLine(json{{"jsonrpc", "2.0"}, {"method", method}, {"params", params}}.dump());
    }

    void Endpoint::respond(const json& id, json result) {
        writeLine(json{{"jsonrpc", "2.0"}, {"id", id}, {"result", result}}.dump());
    }

    void Endpoint::respondError(const json& id, const RpcError& error) {
        json err = {{"code", error.code}, {"message", error.message}};
        if (!error.data.is_null()) {
            err["data"] = error.data;
        }
        writeLine(json{{"jsonrpc", "2.0"}, {"id", id}, {"error", err}}.dump());
    }

    void Endpoint::respondError(const json& id, int code, const std::string& message) {
        respondError(id, RpcError{code, message, json()});
    }

    void Endpoint::writeLine(const std::string& line) {
        std::lock_guard lock(writeMutex_);
        if (transport_) {
            transport_->writeLine(line);
        }
    }

    void Endpoint::failPending(const std::string& reason) {
        std::map<long long, Pending> pending;
        {
            std::lock_guard lock(pendingMutex_);
            pending.swap(pending_);
        }
        for (auto& [id, p] : pending) {
            Response r = closedResponse(reason);
            if (p.callback) {
                p.callback(r);
            }
            p.promise.set_value(std::move(r));
        }
    }

    void Endpoint::readerLoop() {
        std::string line;
        while (!closing_ && transport_->readLine(line)) {
            if (line.empty()) {
                continue;
            }
            try {
                dispatch(json::parse(line));
            } catch (const std::exception& e) {
                log(LogLevel::Warn, std::string("bad message: ") + e.what() + " (" +
                                        line.substr(0, std::min<size_t>(line.size(), 200)) + ")");
            }
        }
        eof_ = true;
        failPending("peer closed the connection");
        if (!closing_) { // a close we asked for is not the peer going away
            handler_.onClosed();
        }
    }

    void Endpoint::dispatch(const json& msg) {
        const bool hasMethod = msg.contains("method") && msg["method"].is_string();
        const bool hasId = msg.contains("id") && !msg["id"].is_null();
        if (hasMethod && hasId) {
            const std::string method = msg["method"];
            const json params = msg.value("params", json::object());
            const json id = msg["id"];
            {
                std::lock_guard lock(inflightMutex_);
                ++inflight_;
            }
            std::thread([this, id, method, params] {
                try {
                    handler_.onRequest(id, method, params);
                } catch (const RpcError& e) {
                    respondError(id, e);
                } catch (const std::exception& e) {
                    respondError(id, -32603, e.what());
                }
                std::lock_guard lock(inflightMutex_);
                --inflight_;
                inflightCv_.notify_all();
            }).detach();
        } else if (hasMethod) {
            handler_.onNotification(msg["method"], msg.value("params", json::object()));
        } else if (hasId) {
            handleResponse(msg);
        }
    }

    void Endpoint::handleResponse(const json& msg) {
        Pending pending;
        bool found = false;
        {
            std::lock_guard lock(pendingMutex_);
            if (msg["id"].is_number_integer()) {
                auto it = pending_.find(msg["id"].get<long long>());
                if (it != pending_.end()) {
                    pending = std::move(it->second);
                    pending_.erase(it);
                    found = true;
                }
            }
        }
        if (!found) {
            log(LogLevel::Warn, "response for unknown request id: " + msg["id"].dump());
            return;
        }
        Response r;
        if (msg.contains("error") && !msg["error"].is_null()) {
            const json& err = msg["error"];
            r.error = RpcError{getInt(err, "code"),
                               (getString(err, "message").empty() ? std::string("Agent error")
                                                                  : getString(err, "message")),
                               err.value("data", json())};
        } else {
            r.result = msg.value("result", json::object());
        }
        if (pending.callback) {
            pending.callback(r);
        }
        pending.promise.set_value(std::move(r));
    }

} // namespace acp
