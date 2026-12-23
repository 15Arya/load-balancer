#pragma once
#include "protocol.h"
#include "scheduler.h"
#include <string>

bool valid_filename(const std::string& name);
long long now_ns();

std::mutex& get_file_mutex(const std::string& filename);

void serve_get(Request& req, const std::string& file_dir, Scheduler& sched, Policy policy, int quantum);

void serve_put(Request& req, const std::string& file_dir);