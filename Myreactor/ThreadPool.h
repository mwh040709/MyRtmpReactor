#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <functional>
#include <sys/syscall.h>
#include <vector>
#include <queue>
#include <thread>
#include <mutex>
#include <atomic>
#include <condition_variable>
class ThreadPool{
private:
    std::vector<std::thread> threads_;
    std::queue<std::function<void()>> taskqueue_;
    std::mutex mutex_;
    std::condition_variable condition_;
    std::atomic_bool stop_;
    std::string threadtype_;
public:
    ThreadPool(size_t threadnum,const std::string &threadtype);
    void addtask(std::function<void()> task);
    size_t size();
    ~ThreadPool();
};