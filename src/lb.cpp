#include <iostream>
#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <atomic>
#include <csignal>
#include <stdexcept>
#include <cstring>
#include <sstream>
#include <fstream>
#include <chrono>
#include <climits>
#include <memory>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

#include "config.h"
#include "protocol.h"

struct Backend {
    std::string ip;
    int         port;
    bool        healthy     = true;
    int         queue_depth = 0;
    std::mutex  mtx; 
    std::atomic<int> in_flight{0};
    std::atomic<int> total_requests{0};
};

static int g_listen_fd = -1;
static bool g_running = true;
static std::vector<std::unique_ptr<Backend>> g_backends;
static std::vector<std::thread> g_client_threads;
static std::mutex               g_threads_mtx;
static std::ofstream g_health_log;
static std::mutex    g_health_log_mtx;
static std::string g_algo = "least-queue";

void handle_signal(int) {
    g_running = false;

    if (g_listen_fd != -1) {
        shutdown(g_listen_fd, SHUT_RDWR);
        close(g_listen_fd);
        g_listen_fd = -1;
    }
}

long long now_ms() {
    auto tp = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(tp.time_since_epoch()).count();
}

int connect_to_backend(const Backend& b) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(b.port);
    inet_pton(AF_INET, b.ip.c_str(), &addr.sin_addr);

    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

void log_health(int backend_idx, const std::string& status, double rtt_ms, int queue_depth)
{
    std::lock_guard<std::mutex> lock(g_health_log_mtx);
    g_health_log << now_ms()    << "," << backend_idx << "," << status      << "," << rtt_ms      << "," << queue_depth << "\n";
    g_health_log.flush();
}

void probe_backend(int idx, int timeout_ms) {
    Backend& b     = *g_backends[idx];
    long long start = now_ms();

    int fd = connect_to_backend(b);
    if (fd < 0) {
        double rtt = now_ms() - start;
        std::lock_guard<std::mutex> lock(b.mtx);
        b.healthy = false;
        log_health(idx, "down", rtt, 0);
        return;
    }

    struct timeval tv;
    tv.tv_sec  = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    std::string req = "HEALTH\n";
    send_all(fd, req.c_str(), req.size());

    try {
        std::vector<char> leftover;
        std::string line = read_line(fd, leftover);
        double rtt       = now_ms() - start;

        if (line.substr(0, 3) == "OK ") {
            int depth = std::stoi(line.substr(3));
            std::lock_guard<std::mutex> lock(b.mtx);
            b.healthy     = true;
            b.queue_depth = depth;
            log_health(idx, "healthy", rtt, depth);
        } else {
            std::lock_guard<std::mutex> lock(b.mtx);
            b.healthy = false;
            log_health(idx, "down", now_ms() - start, 0);
        }
    } catch (...) {
        double rtt = now_ms() - start;
        std::lock_guard<std::mutex> lock(b.mtx);
        b.healthy = false;
        log_health(idx, "down", rtt, 0);
    }
    close(fd);
}

void health_checker_thread(int idx, int interval_ms) {
    while (g_running) {
        probe_backend(idx, interval_ms);
        int slept = 0;
        while (g_running && slept < interval_ms) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            slept += 100;
        }
    }
}

Backend* select_backend() {
    Backend* best     = nullptr;
    int      best_val = INT_MAX;

    for (auto& bp : g_backends) {
        Backend& b = *bp;

        std::lock_guard<std::mutex> lock(b.mtx);
        if (!b.healthy) continue; 

        int val = 0;
        if (g_algo == "least-queue") {
            val = b.queue_depth;
        } else {
            val = b.in_flight.load();
        }

        if (val < best_val) {
            best_val = val;
            best     = &b;
        }
    }
    return best;   
}

void forward_request(int client_fd, Backend& backend) {
    int backend_fd = connect_to_backend(backend);
    if (backend_fd < 0) {
        send_err(client_fd, "backend unavailable");
        close(client_fd);
        return;
    }

    backend.in_flight++;
    backend.total_requests++;
    try {
        std::vector<char> leftover;
        std::string line = read_line(client_fd, leftover);
        std::vector<std::string> tokens;
        std::istringstream ss(line);
        std::string tok;

        while (ss >> tok) tokens.push_back(tok);
        std::string op = tokens.empty() ? "" : tokens[0];
        std::string fwd = line + "\n";

        send_all(backend_fd, fwd.c_str(), fwd.size());

        std::vector<char> bleft;
        std::string resp_line = read_line(backend_fd, bleft);
        send_all(client_fd, (resp_line + "\n").c_str(), resp_line.size() + 1);

        if (op == "GET" && resp_line.substr(0, 3) == "OK ") {
            size_t bytes = std::stoul(resp_line.substr(3));
            if (!bleft.empty()) {
                size_t to_send = std::min(bleft.size(), bytes);
                send_all(client_fd, bleft.data(), to_send);
                bytes -= to_send;
            }

            char buf[4096];
            while (bytes > 0) {
                size_t  to_read = std::min(bytes, sizeof(buf));
                ssize_t n       = recv(backend_fd, buf, to_read, 0);
                if (n <= 0) break;
                send_all(client_fd, buf, n);
                bytes -= n;
            }

        } else if (op == "PUT" && resp_line.substr(0, 3) == "OK ") {
            size_t bytes = tokens.size() >= 3 ? std::stoul(tokens[2]) : 0;

            if (!leftover.empty()) {
                size_t to_send = std::min(leftover.size(), bytes);
                send_all(backend_fd, leftover.data(), to_send);
                bytes -= to_send;
            }

            char buf[4096];
            while (bytes > 0) {
                size_t  to_read = std::min(bytes, sizeof(buf));
                ssize_t n       = recv(client_fd, buf, to_read, 0);
                if (n <= 0) break;
                send_all(backend_fd, buf, n);
                bytes -= n;
            }

            try {
                std::vector<char> fleft;
                std::string final_resp = read_line(backend_fd, fleft);
                send_all(client_fd,
                         (final_resp + "\n").c_str(),
                         final_resp.size() + 1);
            } catch (...) {}
        }

    } catch (const std::exception& e) {
        std::cerr << "[lb] forward error: " << e.what() << "\n";
        try { send_err(client_fd, "backend failed"); } catch (...) {}
    }

    close(backend_fd);
    close(client_fd);
    backend.in_flight--;
}

void print_report() {
    std::cout << "\n── load balancer shutdown report ─────────\n";
    int total = 0;
    for (int i = 0; i < (int)g_backends.size(); i++) {
        int n = g_backends[i]->total_requests.load();
        std::cout << "  backend " << i << " (" << g_backends[i]->ip << ":" << g_backends[i]->port << ")" << " → " << n << " requests\n";
        total += n;
    }
    std::cout << "  total: " << total << " requests\n";
    std::cout << "──────────────────────────────────────────\n";
}

int main(int argc, char* argv[]) {
    std::string config_path = "config.json";
    std::string health_log  = "health.log";

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if      (arg == "--config")     config_path = argv[++i];
        else if (arg == "--algo")       g_algo      = argv[++i];
        else if (arg == "--health-log") health_log  = argv[++i];
        else {
            std::cerr << "error: unknown flag " << arg << "\n";
            return 1;
        }
    }
    
    if (g_algo != "least-queue" && g_algo != "least-conn") {
        std::cerr << "error: --algo must be least-queue or least-conn\n";
        return 1;
    }
    
    Config cfg;
    try { cfg = load_config(config_path); }
    catch (const std::exception& e) {
        std::cerr << e.what() << "\n"; return 1;
    }
    
    g_health_log.open(health_log);
    if (!g_health_log) {
        std::cerr << "error: cannot open health log: " << health_log << "\n";
        return 1;
    }
    g_health_log << "timestamp,backend,status,rtt_ms,queue_depth\n";
    g_health_log.flush();

    for (auto& bc : cfg.backends) {
        auto b  = std::make_unique<Backend>();
        b->ip   = bc.ip;
        b->port = bc.port;
        g_backends.push_back(std::move(b));
    }
    
    g_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listen_fd < 0) { perror("socket"); return 1; }

    int opt = 1;
    setsockopt(g_listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(cfg.lb_port);
    inet_pton(AF_INET, cfg.lb_ip.c_str(), &addr.sin_addr);

    if (bind(g_listen_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("bind"); return 1;
    }
    if (listen(g_listen_fd, 128) < 0) {
        perror("listen"); return 1;
    }

    signal(SIGINT,  handle_signal);
    signal(SIGTERM, handle_signal);

    std::cout << "load balancer on " << cfg.lb_ip << ":" << cfg.lb_port << " algo=" << g_algo << "\n";

    std::vector<std::thread> health_threads;
    for (int i = 0; i < (int)g_backends.size(); i++) {
        health_threads.emplace_back(health_checker_thread, i, cfg.health_interval_ms);
    }

    while (g_running) {
        struct sockaddr_in client_addr{};
        socklen_t client_len = sizeof(client_addr);

        int client_fd = accept(g_listen_fd, (struct sockaddr*)&client_addr, &client_len);
        if (client_fd < 0) {
            if (!g_running) break;
            perror("accept");
            continue;
        }
        
        Backend* b = select_backend();
        if (!b) {
            send_err(client_fd, "no healthy backends");
            close(client_fd);
            continue;
        }
        
        {
            std::lock_guard<std::mutex> lock(g_threads_mtx);
            g_client_threads.emplace_back([client_fd, b]() {
                forward_request(client_fd, *b);
            });
        }
    }
    
    {
        std::lock_guard<std::mutex> lock(g_threads_mtx);
        for (auto& t : g_client_threads)
            if (t.joinable()) t.join();
    }

    for (auto& t : health_threads)
        if (t.joinable()) t.join();

    g_health_log.close();
    print_report();
    return 0;
}