#include <iostream>
#include <string>
#include <thread>
#include <vector>
#include <stdexcept>
#include <csignal>
#include <sstream>
#include <fstream>
#include <mutex>
#include <algorithm>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

#include "config.h"
#include "protocol.h"
#include "scheduler.h"
#include "worker.h"

static int g_listen_fd = -1;
static bool g_running   = true;
static Scheduler* g_sched = nullptr;

static std::ofstream g_csv;
static std::mutex g_csv_mtx;
static std::vector<Request> g_metrics;
static std::mutex g_metrics_mtx;

void open_csv(const std::string& path) {
    g_csv.open(path);
    if (!g_csv) throw std::runtime_error("cannot open metrics file: " + path);
    g_csv << "request_id,op,filename,bytes,rounds," << "forfeited_bytes,arrival_ns,start_ns,finish_ns\n";
    g_csv.flush();
}

void record_metrics(const Request& req) {
    std::lock_guard<std::mutex> lock(g_csv_mtx);
    g_csv << req.request_id << "," << req.op << "," << req.filename << "," << req.bytes << "," << req.rounds  
    << "," << req.forfeited  << "," << req.arrival_ns << "," << req.start_ns   << "," << req.finish_ns  << "\n";
    g_csv.flush();

    std::lock_guard<std::mutex> mlock(g_metrics_mtx);
    g_metrics.push_back(req);
}

void print_summary() {
    std::lock_guard<std::mutex> lock(g_metrics_mtx);

    if (g_metrics.empty()) {
        std::cout << "no requests completed\n";
        return;
    }

    long long min_arrival = g_metrics[0].arrival_ns;
    long long max_finish = g_metrics[0].finish_ns;

    for (const auto& r : g_metrics) {
        min_arrival = std::min(min_arrival, r.arrival_ns);
        max_finish = std::max(max_finish,  r.finish_ns);
    }

    double window_s = (max_finish - min_arrival) / 1e9;
    double throughput = g_metrics.size() / window_s;

    std::cout << "\n── shutdown summary ──────────────────────\n";
    std::cout << "  completed requests : " << g_metrics.size()  << "\n";
    std::cout << "  observation window : " << window_s << " s\n";
    std::cout << "  throughput         : " << throughput << " req/s\n";
    std::cout << "──────────────────────────────────────────\n";
}

void handle_signal(int) {
    g_running = false;
    if (g_listen_fd != -1) {
        shutdown(g_listen_fd, SHUT_RDWR);
        close(g_listen_fd);
        g_listen_fd = -1;
    }
    if (g_sched) g_sched->stop();
}

void handle_health(int client_fd, Scheduler& sched) {
    int depth = sched.queue_depth();
    send_ok(client_fd, depth);
    close(client_fd);
}

void worker_thread(Scheduler& sched, const std::string& file_dir, Policy policy, int quantum)
{
    while (true) {
        Request req;

        try {
            req = sched.pop();
        } catch (ShutdownException&) {
            break;
        }

        try {
            if (req.op == "GET") {
                serve_get(req, file_dir, sched, policy, quantum);
            } else if (req.op == "PUT") {
                serve_put(req, file_dir);
            }
        } catch (const std::exception& e) {
            std::cerr << "[worker] error serving request " << req.request_id << ": " << e.what() << "\n";
            if (req.client_fd >= 0) close(req.client_fd);
        }
        if (req.finish_ns > 0) {
            record_metrics(req);
        }
    }

    std::cout << "[worker] thread exiting\n";
}

void acceptor_loop(int listen_fd, Scheduler& sched) {
    static int next_id = 0;

    while (g_running) {
        struct sockaddr_in client_addr{};
        socklen_t client_len = sizeof(client_addr);

        int client_fd = accept(listen_fd, (struct sockaddr*)&client_addr, &client_len);
        if (client_fd < 0) {
            if (!g_running) break;
            perror("accept");
            continue;
        }
        struct timeval tv{5, 0};
        setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        try {
            std::vector<char> leftover;
            std::string line = read_line(client_fd, leftover);
            Request req = parse_request(line, client_fd, leftover);
            req.request_id = next_id++;
            req.arrival_ns = now_ns();
            if (req.op == "HEALTH") {
                handle_health(client_fd, sched);
                continue;
            }
            sched.push(req);

        } catch (const std::exception& e) {
            std::cerr << "[acceptor] dropping connection: " << e.what() << "\n";
            close(client_fd);
        }
    }
    std::cout << "[acceptor] loop exiting\n";
}

int main(int argc, char* argv[]) {
    std::string config_path = "config.json";
    std::string sched_policy = "";
    std::string file_dir = "";
    std::string metrics_out = "metrics.csv";
    int quantum = -1;

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if      (arg == "--config") config_path = argv[++i];
        else if (arg == "--sched") sched_policy = argv[++i];
        else if (arg == "--file") file_dir = argv[++i];
        else if (arg == "--quantum") quantum = std::stoi(argv[++i]);
        else if (arg == "--metrics-out") metrics_out = argv[++i];
        else if (arg == "--p") { ++i; }
        else {
            std::cerr << "error: unknown flag " << arg << "\n";
            return 1;
        }
    }

    if (sched_policy.empty()) {
        std::cerr << "error: --sched is required\n";
        return 1;
    }
    if (file_dir.empty()) {
        std::cerr << "error: --file is required\n";
        return 1;
    }
    if ((sched_policy == "rr" || sched_policy == "drr") && quantum < 0) {
        std::cerr << "error: --quantum required for " << sched_policy << "\n";
        return 1;
    }
    if ((sched_policy == "fcfs" || sched_policy == "sjf") && quantum >= 0) {
        std::cerr << "error: --quantum not allowed for " << sched_policy << "\n";
        return 1;
    }
    Config cfg;
    try {
        cfg = load_config(config_path);
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    Policy policy;
    try {
        policy = parse_policy(sched_policy);
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    Scheduler sched(policy, quantum);
    g_sched = &sched;
    try {
        open_csv(metrics_out);
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    g_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listen_fd < 0) { perror("socket"); return 1; }

    int opt = 1;
    setsockopt(g_listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(cfg.server_port);
    inet_pton(AF_INET, cfg.server_ip.c_str(), &addr.sin_addr);

    if (bind(g_listen_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("bind"); return 1;
    }
    if (listen(g_listen_fd, 128) < 0) {
        perror("listen"); return 1;
    }

    std::cout << "server listening on " << cfg.server_ip << ":" << cfg.server_port << " sched=" << sched_policy << " workers=" << cfg.server_threads << "\n";
    signal(SIGINT,  handle_signal);
    signal(SIGTERM, handle_signal);
    std::vector<std::thread> workers;
    for (int i = 0; i < cfg.server_threads; i++) {
        workers.emplace_back(worker_thread, std::ref(sched), file_dir, policy, quantum);
    }
    acceptor_loop(g_listen_fd, sched);
    for (auto& t : workers) t.join();
    g_csv.close();
    print_summary();
    return 0;
}