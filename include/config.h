#pragma once 
#include <string>
#include <vector>
#include <fstream>
#include <iostream>
#include "nlohmann/json.hpp"

using json = nlohmann::json;

struct BackendConfig {
    std::string ip;
    int port;
};

struct Config {
    std::string server_ip;
    int server_port;
    int server_threads;
    int client_threads;

    std::string lb_ip;
    int lb_port;
    int health_interval_ms;
    std::vector<BackendConfig> backends;
};

inline void require(const json& j, const std::string& key, const std::string& context) {
    if (!j.contains(key)) throw std::runtime_error("error: missing required field '" + context + "'");
}

inline Config load_config(const std::string& path) {
    std::ifstream f(path);
    if (!f) throw std::runtime_error("cannot open config: " + path);

    json j;
    try { j = json::parse(f); }
    catch (const json::exception& e) {
        throw std::runtime_error("error: malformed JSON in config");
    }

    Config cfg;

    require(j, "server", "server");
    auto& s = j["server"];
    require(s, "ip", "server.ip");
    require(s, "port", "server.port");
    require(s, "server_threads", "server.server_threads");
    require(s, "client_threads", "server.client_threads");

    cfg.server_ip = s["ip"].get<std::string>();
    cfg.server_port = s["port"].get<int>();
    cfg.server_threads = s["server_threads"].get<int>();
    cfg.client_threads = s["client_threads"].get<int>();

    if (j.contains("load_balancer")) {
        auto& lb = j["load_balancer"];
        require(lb, "ip", "load_balancer.ip");
        require(lb, "port", "load_balancer.port");
        require(lb, "health_interval_ms","load_balancer.health_interval_ms");
        require(lb, "backends", "load_balancer.backends");

        cfg.lb_ip = lb["ip"].get<std::string>();
        cfg.lb_port = lb["port"].get<int>();
        cfg.health_interval_ms = lb["health_interval_ms"].get<int>();

        for (auto& b : lb["backends"]) {
            BackendConfig bc;
            bc.ip = b["ip"].get<std::string>();
            bc.port = b["port"].get<int>();
            cfg.backends.push_back(bc); 
        }

        if (cfg.backends.size() != 4)
            throw std::runtime_error("error: load_balancer.backends must have exactly 4 entries");
    }

    return cfg;
}