#include "tabu.hpp"
#include <algorithm>
#include <chrono>
#include <queue>
#include <random>
#include <utility>
#include <vector>

struct SimulationResult {
    long long sum_cj;
    std::vector<int> bottlenecks;
};

SimulationResult run_simulation(std::vector<Task>& tasks, int max_procs, const std::vector<double>& weights, bool save) {
    int n = static_cast<int>(tasks.size());

    std::vector<int> pending(n);
    for (int i = 0; i < n; ++i) {
        pending[i] = i;
    }

    std::sort(pending.begin(), pending.end(), [&](int a, int b) {
        if (tasks[a].arrival_time != tasks[b].arrival_time) {
            return tasks[a].arrival_time > tasks[b].arrival_time;
        }
        return tasks[a].id > tasks[b].id;
    });

    std::vector<int> free_procs(max_procs);
    for (int p = 0; p < max_procs; ++p) {
        free_procs[p] = max_procs - 1 - p;
    }

    using BusyEvent = std::pair<long long, int>;
    std::priority_queue<BusyEvent, std::vector<BusyEvent>, std::greater<BusyEvent>> busy_procs;

    std::vector<int> ready;
    ready.reserve(n);

    std::vector<int> next_ready;
    next_ready.reserve(n);

    std::vector<std::pair<long long, int>> wait_times;
    if (!save) {
        wait_times.reserve(n);
    }

    long long current_time = 0;
    long long sum_cj = 0;

    while (!pending.empty() || !ready.empty()) {
        if (ready.empty() && !pending.empty() && tasks[pending.back()].arrival_time > current_time) {
            current_time = tasks[pending.back()].arrival_time;
        }

        while (!busy_procs.empty() && busy_procs.top().first <= current_time) {
            free_procs.push_back(busy_procs.top().second);
            busy_procs.pop();
        }

        while (!pending.empty() && tasks[pending.back()].arrival_time <= current_time) {
            ready.push_back(pending.back());
            pending.pop_back();
        }

        if (ready.size() > 1) {
            std::sort(ready.begin(), ready.end(), [&](int a, int b) {
                double score_a = static_cast<double>(tasks[a].duration) * weights[a];
                double score_b = static_cast<double>(tasks[b].duration) * weights[b];
                if (score_a != score_b) return score_a < score_b;
                if (tasks[a].size != tasks[b].size) return tasks[a].size < tasks[b].size;
                return tasks[a].id < tasks[b].id;
            });
        }

        bool scheduled_any = false;
        next_ready.clear();

        for (int idx : ready) {
            int req_size = tasks[idx].size;
            if (req_size <= static_cast<int>(free_procs.size())) {
                long long start_t = current_time;
                long long end_t = start_t + tasks[idx].duration;

                if (save) {
                    tasks[idx].start_time = start_t;
                    tasks[idx].end_time = end_t;
                    tasks[idx].assigned_processors.clear();
                    if (req_size > 0) {
                        tasks[idx].assigned_processors.assign(
                            free_procs.end() - req_size,
                            free_procs.end()
                        );
                    }
                } else {
                    long long wait = start_t - tasks[idx].arrival_time;
                    if (wait > 0) {
                        wait_times.push_back({wait, idx});
                    }
                }

                if (req_size > 0 && tasks[idx].duration > 0) {
                    for (int j = 0; j < req_size; ++j) {
                        int p = free_procs.back();
                        free_procs.pop_back();
                        busy_procs.push({end_t, p});
                    }
                }

                sum_cj += end_t;
                scheduled_any = true;
            } else {
                next_ready.push_back(idx);
            }
        }

        ready.swap(next_ready);

        if (!scheduled_any) {
            long long next_proc_free = busy_procs.empty() ? 2000000000000000000LL : busy_procs.top().first;
            long long next_arrival = pending.empty() ? 2000000000000000000LL : tasks[pending.back()].arrival_time;
            long long next_time = std::min(next_proc_free, next_arrival);
            current_time = (next_time > current_time) ? next_time : (current_time + 1);
        }
    }

    std::vector<int> bottlenecks;
    if (!save && !wait_times.empty()) {
        int top_k = std::min(static_cast<int>(wait_times.size()), 64);
        std::nth_element(wait_times.begin(), wait_times.begin() + top_k - 1, wait_times.end(),
            [](const std::pair<long long, int>& a, const std::pair<long long, int>& b) {
                return a.first > b.first;
            });
        bottlenecks.reserve(top_k);
        for (int i = 0; i < top_k; ++i) {
            bottlenecks.push_back(wait_times[i].second);
        }
    }

    return {sum_cj, bottlenecks};
}

void solveTabu(std::vector<Task>& tasks, int max_processors) {
    if (tasks.empty() || max_processors <= 0) {
        return;
    }

    auto start_clock = std::chrono::steady_clock::now();
    int n = static_cast<int>(tasks.size());

    for (int i = 0; i < n; ++i) {
        if (tasks[i].size > max_processors) {
            tasks[i].size = max_processors;
        }
        if (tasks[i].size < 0) {
            tasks[i].size = 0;
        }
    }

    std::vector<double> current_weights(n, 1.0);
    std::vector<double> best_weights = current_weights;

    SimulationResult init_res = run_simulation(tasks, max_processors, best_weights, false);
    long long best_score = init_res.sum_cj;
    std::vector<int> current_bottlenecks = init_res.bottlenecks;

    std::vector<int> tabu_until(n, 0);
    int tabu_tenure = std::max(5, std::min(50, n / 20));
    int neighbors_to_check = 10;

    std::mt19937 rng(42);
    std::uniform_real_distribution<double> step_dist(0.75, 1.30);
    std::uniform_int_distribution<int> all_task_dist(0, n - 1);

    int iter = 0;
    while (true) {
        iter++;
        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - start_clock).count() > 850) {
            break;
        }

        int best_cand_idx = -1;
        double best_cand_weight = 1.0;
        long long best_cand_score = 4000000000000000000LL;
        std::vector<int> best_cand_bottlenecks;

        for (int k = 0; k < neighbors_to_check; ++k) {
            int idx;
            if (!current_bottlenecks.empty() && k < neighbors_to_check - 2) {
                std::uniform_int_distribution<int> b_dist(0, static_cast<int>(current_bottlenecks.size()) - 1);
                idx = current_bottlenecks[b_dist(rng)];
            } else {
                idx = all_task_dist(rng);
            }

            double old_w = current_weights[idx];
            double new_w = old_w * step_dist(rng);
            if (new_w < 0.25) new_w = 0.25;
            if (new_w > 4.0) new_w = 4.0;

            current_weights[idx] = new_w;
            SimulationResult res = run_simulation(tasks, max_processors, current_weights, false);
            current_weights[idx] = old_w;

            bool is_tabu = (tabu_until[idx] > iter);
            if (!is_tabu || res.sum_cj < best_score) {
                if (res.sum_cj < best_cand_score) {
                    best_cand_score = res.sum_cj;
                    best_cand_idx = idx;
                    best_cand_weight = new_w;
                    best_cand_bottlenecks = std::move(res.bottlenecks);
                }
            }
        }

        if (best_cand_idx != -1) {
            current_weights[best_cand_idx] = best_cand_weight;
            tabu_until[best_cand_idx] = iter + tabu_tenure;
            current_bottlenecks = std::move(best_cand_bottlenecks);

            if (best_cand_score < best_score) {
                best_score = best_cand_score;
                best_weights = current_weights;
            }
        }
    }

    run_simulation(tasks, max_processors, best_weights, true);

    std::sort(tasks.begin(), tasks.end(), [](const Task& a, const Task& b) {
        return a.id < b.id;
    });
}