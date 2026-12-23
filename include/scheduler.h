#pragma once
#include <deque>
#include <vector>
#include <mutex>
#include <condition_variable>
#include <stdexcept>
#include <string>
#include "protocol.h"

enum class Policy { FCFS, SJF, RR, DRR };

inline Policy parse_policy(const std::string& s) {
    if (s == "fcfs") return Policy::FCFS;
    if (s == "sjf")  return Policy::SJF;
    if (s == "rr")   return Policy::RR;
    if (s == "drr")  return Policy::DRR;
    throw std::runtime_error("unknown policy: " + s);
}

class Scheduler {
public:
    Scheduler(Policy p, int quantum_bytes = 0);

    void push(Request req);
    Request pop();
    int queue_depth();
    void stop();
    bool is_stopped();

private:
    Policy policy_;
    int quantum_;

    std::deque<Request> queue_;
    std::mutex mtx_;
    std::condition_variable cv_;
    bool shutdown_ = false;

    void push_locked(Request req);   
    Request pick_locked();              
};

struct ShutdownException {};