#include "worker.h"
#include "protocol.h"
#include "scheduler.h"

#include <fstream>
#include <string>
#include <sys/stat.h>
#include <filesystem>
#include <unistd.h>
#include <algorithm>
#include <map>

static std::mutex g_file_map_mtx;
static std::map<std::string, std::mutex*> g_file_mutexes;

std::mutex& get_file_mutex(const std::string& filename) {
    std::lock_guard<std::mutex> lock(g_file_map_mtx);
    if (g_file_mutexes.find(filename) == g_file_mutexes.end()) {
        g_file_mutexes[filename] = new std::mutex();
    }
    return *g_file_mutexes[filename];
}

namespace fs = std::filesystem;

bool valid_filename(const std::string& name) {
    if (name.empty()) return false;
    if (name == ".") return false;
    if (name == "..") return false;
    if (name.find('/') != std::string::npos) return false;
    return true;
}

long long now_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1'000'000'000LL + ts.tv_nsec;
}

void serve_get(Request& req, const std::string& file_dir, Scheduler& sched, Policy policy, int quantum)
{
    std::string filepath = file_dir + "/" + req.filename;
    if (!valid_filename(req.filename)) {
        send_err(req.client_fd, "invalid filename");
        close(req.client_fd);
        return;
    }

    if (req.rounds == 0) {
        struct stat st;
        if (stat(filepath.c_str(), &st) < 0) {
            send_err(req.client_fd, "file not found: " + req.filename);
            close(req.client_fd);
            return;
        }

        req.file = std::make_shared<std::ifstream>(filepath, std::ios::binary);
        if (!req.file->is_open()) {
            send_err(req.client_fd, "cannot open file");
            close(req.client_fd);
            return;
        }

        // take the size from the open file, not from stat(): a PUT may have
        // replaced the file in between
        req.file->seekg(0, std::ios::end);
        req.bytes = req.file->tellg();
        req.bytes_remaining = req.bytes;
        req.file_offset = 0;
        req.start_ns = now_ns();
        send_ok(req.client_fd, req.bytes);
    }

    std::ifstream& file = *req.file;
    file.clear();
    file.seekg(req.file_offset);
    size_t allowance = 0;
    if (policy == Policy::FCFS || policy == Policy::SJF) {
        allowance = req.bytes;          
    } else if (policy == Policy::RR) {
        allowance = quantum;
    } else if (policy == Policy::DRR) {
        allowance = quantum + req.deficit;
        req.deficit = 0;                
    }

    req.rounds++;
    size_t bytes_this_round = 0;
    bool done = false;

    std::string line;
    while (std::getline(file, line)) {

        bool at_eof = file.eof();
        if (!at_eof) {
            line += '\n';
        }

        size_t line_bytes = line.size();

        if (policy == Policy::RR || policy == Policy::DRR) {

            if (bytes_this_round + line_bytes > allowance) {

                if (policy == Policy::RR && bytes_this_round == 0) {
                    send_all(req.client_fd, line.c_str(), line_bytes);
                    bytes_this_round += line_bytes;
                    req.file_offset += line_bytes;
                    req.bytes_remaining -= line_bytes;
                    break;
                }

                size_t used = bytes_this_round;
                size_t forfeited = allowance - used;

                if (policy == Policy::RR) {
                    req.forfeited += forfeited;
                }
                if (policy == Policy::DRR) {
                    req.deficit = forfeited;    
                }

                break;
            }
        }

        send_all(req.client_fd, line.c_str(), line_bytes);

        bytes_this_round += line_bytes;
        req.file_offset += line_bytes;
        req.bytes_remaining -= line_bytes;

        if (req.bytes_remaining == 0 || at_eof) {
            done = true;
            break;
        }
    }

    if (done) {
        req.file.reset();
        req.finish_ns = now_ns();
        close(req.client_fd);
    } else {
        sched.push(req);
    }
}

void serve_put(Request& req, const std::string& file_dir) {

    if (!valid_filename(req.filename)) {
        send_err(req.client_fd, "invalid filename");
        close(req.client_fd);
        return;
    }

    req.start_ns = now_ns();
    req.rounds = 1;
    send_ok(req.client_fd, 0);
    std::vector<char> body;
    body.resize(req.bytes);

    size_t remaining = req.bytes;
    size_t collected = 0;

    if (!req.leftover.empty()) {
        size_t to_take = std::min(req.leftover.size(), remaining);
        std::copy(req.leftover.begin(), req.leftover.begin() + to_take, body.begin());
        collected += to_take;
        remaining -= to_take;
    }

    char buf[4096];
    while (remaining > 0) {
        size_t  to_read = std::min(remaining, sizeof(buf));
        ssize_t n = recv(req.client_fd, buf, to_read, 0);

        if (n <= 0) {
            send_err(req.client_fd, "connection lost during PUT");
            close(req.client_fd);
            return;
        }

        std::copy(buf, buf + n, body.begin() + collected);
        collected += n;
        remaining -= n;
    }

    {
        std::lock_guard<std::mutex> flock(get_file_mutex(req.filename));

        std::string filepath = file_dir + "/" + req.filename;
        // write to a temporary file, then rename it into place, so a GET never
        // sees a half-written file
        std::string tmppath = file_dir + "/." + req.filename + ".tmp";
        std::ofstream file(tmppath, std::ios::binary);

        if (!file.is_open()) {
            send_err(req.client_fd, "cannot create file");
            close(req.client_fd);
            return;
        }

        file.write(body.data(), body.size());
        file.close();

        std::error_code ec;
        if (file) fs::rename(tmppath, filepath, ec);
        if (!file || ec) {
            std::error_code ignored;
            fs::remove(tmppath, ignored);
            send_err(req.client_fd, "cannot save file");
            close(req.client_fd);
            return;
        }
    }

    send_ok(req.client_fd, 0);

    req.finish_ns = now_ns();
    req.bytes_remaining = 0;
    req.forfeited = 0;

    close(req.client_fd);
}