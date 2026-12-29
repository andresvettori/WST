// User-mode NAT network backend for the NatFeats ETHERNET interface, built on libslirp (the stack QEMU uses).
// The guest sees a 10.0.2.0/24 network: gateway 10.0.2.2, DNS 10.0.2.3, itself 10.0.2.15. Outgoing TCP/UDP/ICMP-echo
// is translated by libslirp into ordinary host sockets, so no driver or administrator rights are needed.
// Compiled only when libslirp was found at configure time (WST_HAVE_SLIRP).
#include "natfeats.h"

#ifdef WST_HAVE_SLIRP
#include <winsock2.h>
#include <ws2tcpip.h>
#include <slirp/libslirp.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>

namespace wst {
namespace {

using Clock = std::chrono::steady_clock;

class SlirpBackend : public NetBackend {
public:
    explicit SlirpBackend(bool hostAccess) {
        SlirpConfig cfg;
        std::memset(&cfg, 0, sizeof cfg);
        cfg.version = 6;
        cfg.in_enabled = true;
        inet_pton(AF_INET, "10.0.2.0", &cfg.vnetwork);
        inet_pton(AF_INET, "255.255.255.0", &cfg.vnetmask);
        inet_pton(AF_INET, "10.0.2.2", &cfg.vhost);
        inet_pton(AF_INET, "10.0.2.15", &cfg.vdhcp_start);
        inet_pton(AF_INET, "10.0.2.3", &cfg.vnameserver);
        cfg.in6_enabled = false;
        cfg.vhostname = "atari";
        cfg.disable_host_loopback = !hostAccess;   // off by default: the guest cannot reach services bound to the host (10.0.2.2 = 127.0.0.1)
        SlirpCb& cb = cb_;      // libslirp keeps the pointer, so it must outlive the constructor
        std::memset(&cb, 0, sizeof cb);
        cb.send_packet = &SlirpBackend::sendPacket;
        cb.guest_error = &SlirpBackend::guestError;
        cb.clock_get_ns = &SlirpBackend::clockNs;
        cb.timer_new = &SlirpBackend::timerNew;
        cb.timer_free = &SlirpBackend::timerFree;
        cb.timer_mod = &SlirpBackend::timerMod;
        cb.notify = &SlirpBackend::notify;
        cb.register_poll_fd = &SlirpBackend::regFd;          // deprecated pair, never left null
        cb.unregister_poll_fd = &SlirpBackend::regFd;
        cb.register_poll_socket = &SlirpBackend::regSocket;
        cb.unregister_poll_socket = &SlirpBackend::regSocket;
        slirp_ = slirp_new(&cfg, &cb, this);
    }
    ~SlirpBackend() override { if (slirp_) slirp_cleanup(slirp_); }
    bool ok() const { return slirp_ != nullptr; }

    void send(const std::uint8_t* f, std::size_t n) override {
        if (slirp_ && n) slirp_input(slirp_, f, int(n));
    }
    bool receive(std::vector<std::uint8_t>& frame) override {
        if (rx_.empty()) return false;
        frame = std::move(rx_.front());
        rx_.pop_front();
        return true;
    }
    void poll() override {
        if (!slirp_) return;
        fds_.clear();
        std::uint32_t timeout = 0;
        slirp_pollfds_fill_socket(slirp_, &timeout, &SlirpBackend::addPoll, this);
        int err = 0;
        if (!fds_.empty()) err = WSAPoll(fds_.data(), ULONG(fds_.size()), 0) == SOCKET_ERROR ? 1 : 0;
        slirp_pollfds_poll(slirp_, err, &SlirpBackend::getRevents, this);
        runTimers();
    }

private:
    struct Timer { SlirpTimerCb cb; void* opaque; std::int64_t expireMs = -1; };

    static SlirpBackend* self(void* o) { return static_cast<SlirpBackend*>(o); }
    static std::int64_t nowNs() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }

    static slirp_ssize_t sendPacket(const void* buf, size_t len, void* o) {
        auto* s = self(o);
        if (s->rx_.size() < 256) s->rx_.emplace_back(static_cast<const std::uint8_t*>(buf), static_cast<const std::uint8_t*>(buf) + len);
        return slirp_ssize_t(len);
    }
    static void guestError(const char* msg, void*) { std::fprintf(stderr, "slirp: %s\n", msg); }
    static std::int64_t clockNs(void*) { return nowNs(); }
    static void* timerNew(SlirpTimerCb cb, void* cbOpaque, void* o) {
        auto* t = new Timer{cb, cbOpaque, -1};
        self(o)->timers_.push_back(t);
        return t;
    }
    static void timerFree(void* t, void* o) {
        auto& v = self(o)->timers_;
        for (auto it = v.begin(); it != v.end(); ++it) if (*it == t) { v.erase(it); break; }
        delete static_cast<Timer*>(t);
    }
    static void timerMod(void* t, std::int64_t expireMs, void*) { static_cast<Timer*>(t)->expireMs = expireMs; }
    static void notify(void*) {}
    static void regSocket(slirp_os_socket, void*) {}
    static void regFd(int, void*) {}

    static int addPoll(slirp_os_socket fd, int events, void* o) {
        WSAPOLLFD p{};
        p.fd = SOCKET(fd);
        if (events & SLIRP_POLL_IN) p.events |= POLLRDNORM;
        if (events & SLIRP_POLL_OUT) p.events |= POLLWRNORM;
        if (events & SLIRP_POLL_PRI) p.events |= POLLRDBAND;
        auto* s = self(o);
        s->fds_.push_back(p);
        return int(s->fds_.size() - 1);
    }
    static int getRevents(int idx, void* o) {
        auto* s = self(o);
        if (idx < 0 || std::size_t(idx) >= s->fds_.size()) return 0;
        const short r = s->fds_[std::size_t(idx)].revents;
        int ev = 0;
        if (r & POLLRDNORM) ev |= SLIRP_POLL_IN;
        if (r & POLLWRNORM) ev |= SLIRP_POLL_OUT;
        if (r & POLLRDBAND) ev |= SLIRP_POLL_PRI;
        if (r & POLLERR) ev |= SLIRP_POLL_ERR;
        if (r & POLLHUP) ev |= SLIRP_POLL_HUP;
        return ev;
    }
    void runTimers() {
        const std::int64_t now = nowNs() / 1000000;
        for (std::size_t i = 0; i < timers_.size(); ++i) {
            Timer* t = timers_[i];
            if (t->expireMs >= 0 && t->expireMs <= now) { t->expireMs = -1; t->cb(t->opaque); }
        }
    }

    SlirpCb cb_{};
    Slirp* slirp_ = nullptr;
    std::deque<std::vector<std::uint8_t>> rx_;
    std::vector<WSAPOLLFD> fds_;
    std::vector<Timer*> timers_;
};

} // namespace

std::unique_ptr<NetBackend> makeSlirpBackend(bool hostAccess) {
    auto b = std::make_unique<SlirpBackend>(hostAccess);
    if (!b->ok()) return nullptr;
    return b;
}

} // namespace wst
#else
namespace wst {
std::unique_ptr<NetBackend> makeSlirpBackend(bool) { return nullptr; }
}
#endif
