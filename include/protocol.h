#pragma once
#include <string>
#include <vector>
#include <stdexcept>
#include <sstream> 
#include <fstream>
#include <memory>
#include <sys/socket.h>

struct Request {
    std::string op;         
    std::string filename;
    size_t bytes = 0;  
    int client_fd = -1;

    size_t bytes_remaining = 0;   
    size_t file_offset = 0;       
    size_t deficit = 0;           
    int rounds = 0;            
    size_t forfeited = 0;         

    long long arrival_ns = 0;
    long long start_ns = 0;
    long long finish_ns = 0;
    int request_id = 0;

    std::vector<char> leftover;

    // GET only: opened in the first round and kept open, so every round reads
    // the same version of the file even if a PUT replaces it meanwhile
    std::shared_ptr<std::ifstream> file;
};

inline std::string read_line(int fd, std::vector<char>& leftover) {
    std::string line;

    for (auto it = leftover.begin(); it != leftover.end(); ) {
        char c = *it;
        it = leftover.erase(it);
        if (c == '\n') return line;
        line += c;
    }

    char buf[4096];
    while (true) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) throw std::runtime_error("connection closed during header read");
        for (int i = 0; i < n; i++) {
            if (buf[i] == '\n') {
                leftover.insert(leftover.end(), buf + i + 1, buf + n);
                return line;
            }
            line += buf[i];
        }
    }
}

inline void send_all(int fd, const char* buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, MSG_NOSIGNAL); 
        if (n <= 0) throw std::runtime_error("send failed");
        sent += n;
    }
}

inline void send_ok(int fd, size_t n) {
    std::string msg = "OK " + std::to_string(n) + "\n";
    send_all(fd, msg.c_str(), msg.size());
}

inline void send_err(int fd, const std::string& reason) {
    std::string msg = "ERR " + reason + "\n";
    send_all(fd, msg.c_str(), msg.size());
}

inline Request parse_request(const std::string& line, int client_fd, std::vector<char>& leftover) {
    Request req;
    req.client_fd = client_fd;
    req.leftover = leftover;

    if (line.empty()) throw std::runtime_error("empty request line");

    std::vector<std::string> tokens;
    std::istringstream ss(line);
    std::string tok;
    while (ss >> tok) tokens.push_back(tok);

    req.op = tokens[0];

    if (req.op == "HEALTH") {
        // nothing else needed
    } else if (req.op == "GET") {
        if (tokens.size() < 2) throw std::runtime_error("GET missing filename");
        req.filename = tokens[1];
    } else if (req.op == "PUT") {
        if (tokens.size() < 3) throw std::runtime_error("PUT missing filename or size");
        req.filename = tokens[1];
        try {
            req.bytes = std::stoul(tokens[2]);
        } catch (...) {
            throw std::runtime_error("PUT byte count not a number");
        }
    } else {
        throw std::runtime_error("unknown op: " + req.op);
    }

    return req;
}