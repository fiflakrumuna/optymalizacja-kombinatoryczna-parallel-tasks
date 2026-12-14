#include "tabu.hpp"
#include <algorithm>
#include <chrono>
#include <climits>
#include <queue>
#include <random>
#include <utility>
#include <vector>

struct SimResult {
    long long total_completion_time;
    std::vector<int> delayed_tasks;
};

SimResult simulate(std::vector<Task>& tasks, int max_processors, const std::vector<double>& weights, bool save_schedule) {
    int n = tasks.size();

    std::vector<int> pending(n);
    for (int i = 0; i < n; ++i) {
        pending[i] = i;
    }

    // Sortujemy malejąco, żeby łatwo zdejmować zadania z końca wektora (pop_back)
    std::sort(pending.begin(), pending.end(), [&](int a, int b) {
        if (tasks[a].arrival_time != tasks[b].arrival_time) {
            return tasks[a].arrival_time > tasks[b].arrival_time;
        }
        return tasks[a].id > tasks[b].id;
    });

    std::vector<int> free_processors(max_processors);
    for (int p = 0; p < max_processors; ++p) {
        free_processors[p] = max_processors - 1 - p;
    }

    // Kolejka przechowuje pary: {czas_zwolnienia, id_procesora}
    using BusyProc = std::pair<long long, int>;
    std::priority_queue<BusyProc, std::vector<BusyProc>, std::greater<BusyProc>> busy_processors;

    std::vector<int> ready;
    ready.reserve(n);

    std::vector<int> remaining_ready;
    remaining_ready.reserve(n);

    std::vector<std::pair<long long, int>> wait_times;
    if (!save_schedule) {
        wait_times.reserve(n);
    }

    long long current_time = 0;
    long long sum_cj = 0;

    while (!pending.empty() || !ready.empty()) {
        if (ready.empty() && !pending.empty() && tasks[pending.back()].arrival_time > current_time) {
            current_time = tasks[pending.back()].arrival_time;
        }

        while (!busy_processors.empty() && busy_processors.top().first <= current_time) {
            free_processors.push_back(busy_processors.top().second);
            busy_processors.pop();
        }

        while (!pending.empty() && tasks[pending.back()].arrival_time <= current_time) {
            ready.push_back(pending.back());
            pending.pop_back();
        }

        if (ready.size() > 1) {
            std::sort(ready.begin(), ready.end(), [&](int a, int b) {
                double priority_a = tasks[a].duration * weights[a];
                double priority_b = tasks[b].duration * weights[b];
                if (priority_a != priority_b) {
                    return priority_a < priority_b;
                }
                if (tasks[a].size != tasks[b].size) {
                    return tasks[a].size < tasks[b].size;
                }
                return tasks[a].id < tasks[b].id;
            });
        }

        bool scheduled_any = false;
        remaining_ready.clear();

        for (int idx : ready) {
            int needed = tasks[idx].size;
            if (needed <= (int)free_processors.size()) {
                long long start_t = current_time;
                long long end_t = start_t + tasks[idx].duration;

                if (save_schedule) {
                    tasks[idx].start_time = start_t;
                    tasks[idx].end_time = end_t;
                    tasks[idx].assigned_processors.clear();
                    if (needed > 0) {
                        tasks[idx].assigned_processors.assign(
                            free_processors.end() - needed,
                            free_processors.end()
                        );
                    }
                } else {
                    long long wait = start_t - tasks[idx].arrival_time;
                    if (wait > 0) {
                        wait_times.push_back({wait, idx});
                    }
                }

                if (needed > 0 && tasks[idx].duration > 0) {
                    for (int j = 0; j < needed; ++j) {
                        int p = free_processors.back();
                        free_processors.pop_back();
                        busy_processors.push({end_t, p});
                    }
                }

                sum_cj += end_t;
                scheduled_any = true;
            } else {
                remaining_ready.push_back(idx);
            }
        }

        ready.swap(remaining_ready);

        if (!scheduled_any) {
            long long next_free = busy_processors.empty() ? LLONG_MAX : busy_processors.top().first;
            long long next_arrival = pending.empty() ? LLONG_MAX : tasks[pending.back()].arrival_time;
            long long next_event = std::min(next_free, next_arrival);
            current_time = (next_event > current_time) ? next_event : (current_time + 1);
        }
    }

    std::vector<int> delayed;
    if (!save_schedule && !wait_times.empty()) {
        int limit = std::min((int)wait_times.size(), 64);
        std::nth_element(wait_times.begin(), wait_times.begin() + limit - 1, wait_times.end(),
            [](const auto& a, const auto& b) {
                return a.first > b.first;
            });
        delayed.reserve(limit);
        for (int i = 0; i < limit; ++i) {
            delayed.push_back(wait_times[i].second);
        }
    }

    return {sum_cj, delayed};
}

void solveTabu(std::vector<Task>& tasks, int max_processors) {
    if (tasks.empty() || max_processors <= 0) {
        return;
    }

    auto start_time = std::chrono::steady_clock::now();
    int n = tasks.size();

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

    SimResult initial = simulate(tasks, max_processors, best_weights, false);
    long long best_score = initial.total_completion_time;
    std::vector<int> delayed_tasks = initial.delayed_tasks;

    std::vector<int> tabu_until(n, 0);
    int tabu_tenure = std::max(5, std::min(50, n / 20));
    int neighborhood_size = 10;

    std::mt19937 rng(42);
    std::uniform_real_distribution<double> weight_mult(0.75, 1.30);
    std::uniform_int_distribution<int> random_task(0, n - 1);

    int iter = 0;
    while (true) {
        iter++;
        auto now = std::chrono::steady_clock::now();
        auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - start_time).count();
        if (elapsed_ms > 850) {
            break;
        }

        int best_neighbor_idx = -1;
        double best_neighbor_weight = 1.0;
        long long best_neighbor_score = LLONG_MAX;
        std::vector<int> best_neighbor_delayed;

        for (int k = 0; k < neighborhood_size; ++k) {
            int idx;
            if (!delayed_tasks.empty() && k < neighborhood_size - 2) {
                std::uniform_int_distribution<int> delayed_dist(0, (int)delayed_tasks.size() - 1);
                idx = delayed_tasks[delayed_dist(rng)];
            } else {
                idx = random_task(rng);
            }

            double old_weight = current_weights[idx];
            double new_weight = std::clamp(old_weight * weight_mult(rng), 0.25, 4.0);

            current_weights[idx] = new_weight;
            SimResult res = simulate(tasks, max_processors, current_weights, false);
            current_weights[idx] = old_weight;

            bool is_tabu = (tabu_until[idx] > iter);
            if (!is_tabu || res.total_completion_time < best_score) {
                if (res.total_completion_time < best_neighbor_score) {
                    best_neighbor_score = res.total_completion_time;
                    best_neighbor_idx = idx;
                    best_neighbor_weight = new_weight;
                    best_neighbor_delayed = res.delayed_tasks;
                }
            }
        }

        if (best_neighbor_idx != -1) {
            current_weights[best_neighbor_idx] = best_neighbor_weight;
            tabu_until[best_neighbor_idx] = iter + tabu_tenure;
            delayed_tasks = best_neighbor_delayed;

            if (best_neighbor_score < best_score) {
                best_score = best_neighbor_score;
                best_weights = current_weights;
            }
        }
    }

    simulate(tasks, max_processors, best_weights, true);

    std::sort(tasks.begin(), tasks.end(), [](const Task& a, const Task& b) {
        return a.id < b.id;
    });
}