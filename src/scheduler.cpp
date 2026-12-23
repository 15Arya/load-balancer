#include "scheduler.h"
#include <algorithm>
#include <stdexcept>

Scheduler::Scheduler(Policy p, int quantum_bytes): policy_(p), quantum_(quantum_bytes) {}

void Scheduler::stop() {
    {
        std::lock_guard<std::mutex> lock(mtx_);
        shutdown_ = true;
    }
    cv_.notify_all();  
}

bool Scheduler::is_stopped() {
    std::lock_guard<std::mutex> lock(mtx_);
    return shutdown_;
}

int Scheduler::queue_depth() {
    std::lock_guard<std::mutex> lock(mtx_);
    return (int)queue_.size();
}

void Scheduler::push(Request req) {
    {
        std::lock_guard<std::mutex> lock(mtx_);
        push_locked(req);
    }
    cv_.notify_one();
}

void Scheduler::push_locked(Request req) {
    if (policy_ == Policy::FCFS || 
        policy_ == Policy::RR   || 
        policy_ == Policy::DRR) {
        queue_.push_back(req);
        return;
    }

    if (policy_ == Policy::SJF) {
        auto it = std::lower_bound(
            queue_.begin(), queue_.end(), req,
            [](const Request& a, const Request& b) {
                return a.bytes < b.bytes;
            }
        );
        queue_.insert(it, req);
        return;
    }
}

Request Scheduler::pick_locked() {
    Request req = queue_.front();
    queue_.pop_front();
    return req;
}

Request Scheduler::pop() {
    std::unique_lock<std::mutex> lock(mtx_);
    cv_.wait(lock, [this] {
        return !queue_.empty() || shutdown_;
    });

    if (shutdown_ && queue_.empty()) throw ShutdownException{};
    return pick_locked();
}