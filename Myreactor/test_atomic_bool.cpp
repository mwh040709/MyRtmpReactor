#include <iostream>
#include <thread>
#include <atomic>
#include <chrono>

// 定义一个全局的原子布尔变量，初始值为 false
std::atomic_bool stop_flag(false); 

void worker_thread() {
    // 子线程安全地不断读取 load() 这个标志位
    while (!stop_flag.load()) {
        std::cout << "子线程正在工作中..." << std::endl;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    std::cout << "收到停止信号，子线程安全退出！" << std::endl;
}

int main() {
    std::thread t(worker_thread);

    std::this_thread::sleep_for(std::chrono::seconds(2));
    
    // 主线程安全地修改 store() 这个标志位
    std::cout << "主线程要求子线程停止..." << std::endl;
    stop_flag.store(true); 

    t.join();
    return 0;
}