#pragma once

#include <nlohmann/json.hpp>
#include <cstdint>
#include <string>
#include <string_view>

#ifndef _WIN32
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <fcntl.h>
#include <mutex>
#include <pthread.h>
#include <sched.h>
#include <thread>
#include <unistd.h>
#endif

namespace NanaBox::GuestCacheReclaim
{
    inline constexpr unsigned LeaseSeconds = 45;

    inline bool ValidNonce(std::string_view nonce)
    {
        if (nonce.size() != 36) return false;
        bool nonzero = false;
        for (std::size_t index = 0; index < nonce.size(); ++index)
        {
            auto digit = nonce[index];
            if (index == 8 || index == 13 || index == 18 || index == 23)
            {
                if (digit != '-') return false;
            }
            else
            {
                if (!(digit >= '0' && digit <= '9') && !(digit >= 'a' && digit <= 'f')) return false;
                nonzero = nonzero || digit != '0';
            }
        }
        return nonzero;
    }

    inline nlohmann::json Status(std::string const& nonce, bool active, char const* state,
        unsigned idleSeconds = 0, std::uint64_t reclaimCount = 0, int error = 0)
    {
        return {{"Nonce", nonce}, {"Mode", active ? "DropCache" : "Disabled"}, {"State", state},
            {"IdleSeconds", idleSeconds}, {"ReclaimCount", reclaimCount}, {"LastErrorCode", error}};
    }

#ifdef _WIN32
    class Controller
    {
    public:
        explicit Controller(bool) {}
        nlohmann::json Query(std::string const& nonce) { return Status(nonce, false, "Unsupported"); }
        nlohmann::json Renew(std::string const& nonce, bool enable)
        {
            return Status(nonce, false, enable ? "Unsupported" : "Disabled");
        }
    };
#else
    class Controller
    {
        using Clock = std::chrono::steady_clock;
        static constexpr auto PollInterval = std::chrono::seconds(10);
        static constexpr auto Lease = std::chrono::seconds(LeaseSeconds);
        static constexpr auto MaximumRenewalGap = std::chrono::seconds(25);
        static constexpr std::size_t WindowSize = 12;

        struct Cpu
        {
            std::uint64_t Busy = 0;
            std::uint64_t Idle = 0;
        };

        struct History
        {
            Cpu Previous;
            std::array<Cpu, WindowSize> Window{};
            std::size_t Index = 0;
            std::size_t Samples = 0;
            unsigned IdleSeconds = 0;
            bool Baseline = false;
            bool Dropped = false;

            static bool Idle(long double busy, long double idle)
            {
                return busy * 1000 <= (busy + idle) * 5;
            }

            bool Observe(Cpu next)
            {
                if (!Baseline || next.Busy < Previous.Busy || next.Idle < Previous.Idle)
                {
                    *this = {};
                    Previous = next;
                    Baseline = true;
                    return false;
                }
                Cpu interval{next.Busy - Previous.Busy, next.Idle - Previous.Idle};
                Previous = next;
                Window[Index] = interval;
                Index = (Index + 1) % WindowSize;
                if (Samples < WindowSize) ++Samples;

                bool intervalIdle = Idle(interval.Busy, interval.Idle);
                IdleSeconds = intervalIdle ? (std::min)(IdleSeconds + 10, 120u) : 0;
                long double busy = 0;
                long double idle = 0;
                for (auto const& sample : Window)
                {
                    busy += sample.Busy;
                    idle += sample.Idle;
                }
                bool windowIdle = Samples == WindowSize && Idle(busy, idle);
                if (!windowIdle) Dropped = false;
                if (windowIdle && intervalIdle) IdleSeconds = 120;
                return windowIdle && intervalIdle && !Dropped;
            }
        };

        const bool Allowed;
        std::mutex Mutex;
        std::condition_variable Changed;
        std::thread Worker;
        Clock::time_point Deadline{};
        std::uint64_t Generation = 0;
        std::uint64_t ReclaimCount = 0;
        unsigned IdleSeconds = 0;
        int Error = 0;
        char const* State = "Disabled";
        bool Active = false;
        bool Stopping = false;

        static bool ReadCpu(Cpu& cpu)
        {
            auto* stat = std::fopen("/proc/stat", "re");
            if (!stat) return false;
            char line[512];
            bool read = std::fgets(line, sizeof(line), stat) != nullptr;
            std::fclose(stat);
            if (!read || line[0] != 'c' || line[1] != 'p' || line[2] != 'u' ||
                (line[3] != ' ' && line[3] != '\t')) return false;
            unsigned long long user, nice, system, idle, wait, irq = 0, softirq = 0, steal = 0;
            if (std::sscanf(line + 4, "%llu %llu %llu %llu %llu %llu %llu %llu",
                &user, &nice, &system, &idle, &wait, &irq, &softirq, &steal) < 5) return false;
            cpu = {user + nice + system + irq + softirq + steal, idle + wait};
            return true;
        }

        static int OpenKnob()
        {
            int fd;
            do { fd = ::open("/proc/sys/vm/drop_caches", O_WRONLY | O_CLOEXEC); }
            while (fd < 0 && errno == EINTR);
            return fd;
        }

        static bool Unavailable(int error)
        {
            return error == ENOENT || error == ENOTDIR || error == EACCES || error == EPERM || error == EROFS;
        }

        void Reset(char const* state)
        {
            ++Generation;
            IdleSeconds = 0;
            Error = 0;
            State = state;
        }

        bool Authorized(Clock::time_point now)
        {
            if (Active && now >= Deadline)
            {
                Active = false;
                Reset("LeaseExpired");
            }
            return Active && !Stopping;
        }

        void Run()
        {
            sched_param parameters{};
            int schedulerError = ::pthread_setschedparam(::pthread_self(), SCHED_IDLE, &parameters);
            std::unique_lock<std::mutex> lock(Mutex);
            while (!Stopping)
            {
                if (!Authorized(Clock::now()))
                {
                    Changed.wait(lock, [this] { return Active || Stopping; });
                    continue;
                }
                const auto generation = Generation;
                if (schedulerError)
                {
                    State = "Error";
                    Error = schedulerError;
                }
                else
                {
                    lock.unlock();
                    int fd = OpenKnob();
                    int error = fd < 0 ? errno : 0;
                    if (fd >= 0) ::close(fd);
                    lock.lock();
                    if (!Authorized(Clock::now()) || generation != Generation) continue;
                    if (error)
                    {
                        State = Unavailable(error) ? "Unsupported" : "Error";
                        Error = error;
                    }
                    else
                    {
                        Sample(lock, generation);
                        continue;
                    }
                }
                Changed.wait_until(lock, (std::min)(Deadline, Clock::now() + PollInterval));
            }
        }

        void Sample(std::unique_lock<std::mutex>& lock, std::uint64_t generation)
        {
            History history;
            auto next = Clock::now() + PollInterval;
            while (Authorized(Clock::now()) && generation == Generation)
            {
                auto now = Clock::now();
                if (now < next)
                {
                    Changed.wait_until(lock, (std::min)(next, Deadline));
                    continue;
                }
                if (now - next >= PollInterval) history = {};
                next = now + PollInterval;

                lock.unlock();
                Cpu cpu;
                bool readable = ReadCpu(cpu);
                lock.lock();
                if (!Authorized(Clock::now()) || generation != Generation) return;
                if (!readable)
                {
                    history = {};
                    IdleSeconds = 0;
                    State = "Error";
                    Error = EIO;
                    continue;
                }
                bool reclaim = history.Observe(cpu);
                IdleSeconds = history.IdleSeconds;
                State = history.Dropped ? "IdleReclaimed" : "WaitingForIdle";
                Error = 0;
                if (reclaim) Drop(lock, generation, history, next);
            }
        }

        void Drop(std::unique_lock<std::mutex>& lock, std::uint64_t generation, History& history,
            Clock::time_point& next)
        {
            lock.unlock();
            int fd = OpenKnob();
            int error = fd < 0 ? errno : 0;
            lock.lock();
            if (!Authorized(Clock::now()) || generation != Generation)
            {
                if (fd >= 0) ::close(fd);
                return;
            }
            // A later policy change can revoke future work while this kernel operation completes.
            lock.unlock();
            if (fd >= 0)
            {
                ssize_t written = ::write(fd, "3\n", 2);
                if (written != 2) error = written < 0 ? errno : EIO;
                ::close(fd);
            }
            Cpu baseline;
            bool readable = !error && ReadCpu(baseline);
            lock.lock();
            if (!error) ++ReclaimCount;
            if (!Authorized(Clock::now()) || generation != Generation) return;
            if (error)
            {
                State = Unavailable(error) ? "Unsupported" : "Error";
                Error = error;
                return;
            }
            if (readable) history.Previous = baseline;
            else history = {};
            history.Dropped = true;
            next = Clock::now() + PollInterval;
            State = "IdleReclaimed";
        }

    public:
        explicit Controller(bool allow) : Allowed(allow) {}

        ~Controller()
        {
            {
                std::lock_guard<std::mutex> guard(Mutex);
                Stopping = true;
            }
            Changed.notify_one();
            if (Worker.joinable()) Worker.join();
        }

        nlohmann::json Query(std::string const& nonce)
        {
            std::lock_guard<std::mutex> guard(Mutex);
            Authorized(Clock::now());
            return Status(nonce, Active, State, IdleSeconds, ReclaimCount, Error);
        }

        nlohmann::json Renew(std::string const& nonce, bool enable)
        {
            std::lock_guard<std::mutex> guard(Mutex);
            auto now = Clock::now();
            Authorized(now);
            if (!enable)
            {
                Active = false;
                Reset("Disabled");
            }
            else if (!Allowed)
            {
                Reset("GuestConsentRequired");
            }
            else
            {
                if (!Worker.joinable()) Worker = std::thread(&Controller::Run, this);
                if (!Active || now - (Deadline - Lease) >= MaximumRenewalGap) Reset("WaitingForIdle");
                Active = true;
                Deadline = now + Lease;
            }
            Changed.notify_one();
            return Status(nonce, Active, State, IdleSeconds, ReclaimCount, Error);
        }
    };
#endif
}
