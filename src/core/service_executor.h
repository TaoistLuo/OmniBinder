/**************************************************************************************************
 * @file        service_executor.h
 * @brief       固定大小共享服务回调线程池
 * @details     承载已解析的 RPC 请求任务；所有任务共享一个全局有界队列、固定 N 线程并发执行。
 *              owner event-loop 保持网络 I/O、控制面、心跳、timer 与响应发送。
 *              线程数在启动时固定，运行期不扩容。
 *
 * @author      taoist.luo
 * @version     2.0.0
 * @date        2026-12-23
 *
 * Copyright (c) 2026 taoist.luo
 * MIT License
 *************************************************************************************************/
#ifndef OMNIBINDER_CORE_SERVICE_EXECUTOR_H
#define OMNIBINDER_CORE_SERVICE_EXECUTOR_H

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace omnibinder {

/* @brief 当前线程是否正在执行服务业务回调任务（线程局部）
 * @return true 表示位于 ServiceExecutor worker 的业务回调作用域
 * @note   仅用于 runtime 把回调内发起的同步 API 以内部任务投递到 owner，
 *         使 owner 在 reply-wait 嵌套轮询期间也能推进这些框架内部调用。 */
bool isServiceCallbackThread();

/*
 * @brief 固定 N 线程的共享回调执行器
 * @note  线程只执行已提交任务；stop() 丢弃尚未开始的任务，等待正在执行的任务返回后 join。
 *        因此卡死在用户回调中的任务会使 stop() 等待，这是进程内线程无法安全强行回收的边界。
 */
class ServiceExecutor {
public:
    ServiceExecutor();
    ~ServiceExecutor();

    /*
     * @brief 创建固定数量的 worker 线程
     * @param[in] thread_count worker 数量（>0）
     * @param[in] queue_limit 等待队列上限（不含正在执行；0 表示不排队）
     * @return true 成功；false 线程创建失败（已回滚已创建线程）
     */
    bool start(uint32_t thread_count, uint32_t queue_limit);

    /*
     * @brief 停止执行器：丢弃等待任务，等待正在执行的任务完成后回收线程
     */
    void stop();

    /*
     * @brief 提交一个任务到共享队列
     * @param[in] job 任务函数
     * @return true 已入队；false 执行器未启动、正在停止或全局在途上限已满
     */
    bool submit(const std::function<void()>& job);

    bool isRunning() const;

private:
    ServiceExecutor(const ServiceExecutor&);
    ServiceExecutor& operator=(const ServiceExecutor&);

    void workerLoop();

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::function<void()> > queue_;
    std::vector<std::thread> workers_;
    bool started_;
    bool stopping_;
    uint64_t max_outstanding_;
    uint64_t outstanding_;
};

} // namespace omnibinder

#endif // OMNIBINDER_CORE_SERVICE_EXECUTOR_H
