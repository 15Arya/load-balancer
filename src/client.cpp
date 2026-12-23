#include <iostream>
#include <fstream>
#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <atomic>
#include <random>
#include <filesystem>
#include <stdexcept>
#include <cstring>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

#include "config.h"
#include "protocol.h"

namespace fs = std::filesystem;

int connect_to_server(const Config& cfg) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) throw std::runtime_error("socket() failed");

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(cfg.server_port);
    inet_pton(AF_INET, cfg.server_ip.c_str(), &addr.sin_addr);

    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        throw std::runtime_error("connect() failed: " + std::string(strerror(errno)));
    }
    return fd;
}

size_t read_response(int fd, std::vector<char>& leftover) {
    std::string line = read_line(fd, leftover);

    if (line.substr(0, 3) == "OK ") {
        return std::stoul(line.substr(3));
    } else if (line.substr(0, 4) == "ERR ") {
        throw std::runtime_error("server error: " + line.substr(4));
    } else {
        throw std::runtime_error("unexpected response: " + line);
    }
}

void do_get(const Config& cfg, const std::string& name) {
    int fd = connect_to_server(cfg);

    std::string req = "GET " + name + "\n";
    send_all(fd, req.c_str(), req.size());

    std::vector<char> leftover;
    size_t file_size = read_response(fd, leftover);

    std::ofstream out(name, std::ios::binary);
    if (!out) throw std::runtime_error("cannot open local file: " + name);
    size_t remaining = file_size;

    if (!leftover.empty()) {
        size_t to_take = std::min(leftover.size(), remaining);
        out.write(leftover.data(), to_take);
        remaining -= to_take;
    }

    char buf[4096];
    while (remaining > 0) {
        size_t  to_read = std::min(remaining, sizeof(buf));
        ssize_t n = recv(fd, buf, to_read, 0);

        if (n <= 0) throw std::runtime_error("connection lost during GET");

        out.write(buf, n);
        remaining -= n;
    }

    out.close();
    close(fd);

    std::cout << "GET " << name << " - received " << file_size << " bytes\n";
}

void do_put(const Config& cfg, const std::string& local_path) {
    if (!fs::exists(local_path)) throw std::runtime_error("file not found: " + local_path);

    size_t file_size = fs::file_size(local_path);

    std::string name = fs::path(local_path).filename().string();

    int fd = connect_to_server(cfg);

    std::string req = "PUT " + name + " " + std::to_string(file_size) + "\n";
    send_all(fd, req.c_str(), req.size());

    std::vector<char> leftover;
    read_response(fd, leftover);

    std::ifstream in(local_path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open file: " + local_path);

    char   buf[4096];
    size_t remaining = file_size;

    while (remaining > 0) {
        size_t to_read = std::min(remaining, sizeof(buf));
        in.read(buf, to_read);
        size_t actually_read = in.gcount();   
        send_all(fd, buf, actually_read);
        remaining -= actually_read;
    }

    in.close();
    read_response(fd, leftover);
    close(fd);

    std::cout << "PUT " << name << " - sent " << file_size << " bytes\n";
}

void do_load(const Config& cfg, const std::string& workload_dir, int N)
{
    std::vector<std::string> files;
    for (const auto& entry : fs::directory_iterator(workload_dir)) {
        if (entry.is_regular_file()) {
            files.push_back(entry.path().string());
        }
    }

    if (files.empty()) throw std::runtime_error("no files in workload dir: " + workload_dir);

    std::cout << "found " << files.size() << " files in " << workload_dir << "\n";
    std::cout << "seeding server...\n";
    for (const auto& f : files) {
        do_put(cfg, f);
    }
    std::cout << "seeding done\n";
    std::atomic<int> counter{0};
    auto thread_fn = [&]() {
        std::mt19937 rng(std::random_device{}());
        std::uniform_int_distribution<int> file_pick(0, files.size() - 1);
        std::uniform_int_distribution<int> op_pick(0, 1);  

        while (true) {
            int my_req = counter.fetch_add(1);
            if (my_req >= N) break;    

            const std::string& fpath = files[file_pick(rng)];
            std::string fname = fs::path(fpath).filename().string();

            try {
                if (op_pick(rng) == 0) {
                    do_get(cfg, fname);
                } else {
                    do_put(cfg, fpath);
                }
            } catch (const std::exception& e) {std::cerr << "[load] request failed: " << e.what() << "\n";
            }
        }
    };
    std::cout << "starting load: " << N << " requests, " << cfg.client_threads << " threads\n";
    std::vector<std::thread> threads;
    for (int i = 0; i < cfg.client_threads; i++) {
        threads.emplace_back(thread_fn);
    }

    for (auto& t : threads) t.join();
    std::cout << "load complete: " << N << " requests done\n";
}

int main(int argc, char* argv[]) {
    std::string config_path = "config.json";
    int requests = -1;
    std::vector<std::string> positional;

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--config") {
            config_path = argv[++i];
        } else if (arg == "--requests") {
            requests = std::stoi(argv[++i]);
        } else {
            positional.push_back(arg);
        }
    }

    if (positional.size() < 2) {
        std::cerr << "usage:\n" << "  ./client get <name>\n" << "  ./client put <path>\n" << "  ./client load <workload-dir> --requests <N>\n";
        return 1;
    }

    std::string op = positional[0];
    std::string target = positional[1];

    if (op == "load" && requests < 0) {
        std::cerr << "error: --requests required for load\n";
        return 1;
    }
    if (op != "load" && requests >= 0) {
        std::cerr << "error: --requests only valid for load\n";
        return 1;
    }

    Config cfg;
    try {
        cfg = load_config(config_path);
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }

    try {
        if (op == "get") {
            do_get(cfg, target);
        } else if (op == "put") {
            do_put(cfg, target);
        } else if (op == "load") {
            do_load(cfg, target, requests);
        } else {
            std::cerr << "error: unknown operation: " << op << "\n";
            return 1;
        }
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }

    return 0;
}