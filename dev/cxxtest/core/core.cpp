// Exercises the hosted GCC 14 libstdc++ on Symbian^3: the pieces the
// libultraship ports (PaperBoat, Shipwright, SpaghettiKart) lean on.
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <ctime>
#include <condition_variable>
#include <cstdio>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <variant>
#include <vector>

namespace {

std::string g_log;
int g_fail = 0;

void check(const char* name, bool ok, const std::string& detail = {}) {
    g_log += std::string(ok ? "ok   " : "FAIL ") + name;
    if (!detail.empty()) {
        g_log += "  (" + detail + ")";
    }
    g_log += "\n";
    if (!ok) {
        g_fail++;
    }
}

struct Base {
    virtual ~Base() = default;
    virtual int value() const { return 1; }
};
struct Derived : Base {
    int value() const override { return 2; }
};

int g_dtors = 0;
struct Counted {
    ~Counted() { g_dtors++; }
};

} // namespace

extern "C" const char* cxxtest_run(void) {
    g_log.clear();
    g_fail = 0;

    // strings + containers
    std::vector<std::string> v = { "pear", "apple", "fig" };
    std::sort(v.begin(), v.end());
    check("vector+sort", v[0] == "apple" && v[2] == "pear");

    std::unordered_map<std::string, int> um;
    for (int i = 0; i < 1000; i++) {
        um["k" + std::to_string(i)] = i;
    }
    check("unordered_map", um.size() == 1000 && um["k777"] == 777);

    std::map<int, std::string> m = { { 3, "c" }, { 1, "a" } };
    check("map", m.begin()->second == "a");

    // smart pointers, RTTI
    {
        auto sp = std::make_shared<Counted>();
        auto sp2 = sp;
        std::weak_ptr<Counted> w = sp;
        sp.reset();
        sp2.reset();
        check("shared_ptr/weak_ptr", g_dtors == 1 && w.expired());
    }
    std::unique_ptr<Base> b = std::make_unique<Derived>();
    check("virtual+dynamic_cast", b->value() == 2 && dynamic_cast<Derived*>(b.get()) != nullptr);

    // exceptions across frames
    std::string caught;
    try {
        std::vector<int> e;
        (void) e.at(5);
    } catch (const std::out_of_range& ex) {
        caught = "out_of_range";
    } catch (...) {
        caught = "other";
    }
    check("exceptions", caught == "out_of_range", caught);

    // variant / optional / function
    std::variant<int, std::string> var = std::string("x");
    std::optional<int> opt = 5;
    std::function<int(int)> f = [](int x) { return x * 3; };
    check("variant/optional/function", std::holds_alternative<std::string>(var) && *opt == 5 && f(4) == 12);

    // streams + format
    std::ostringstream os;
    os << "pi=" << 3.25 << " n=" << 42;
    check("ostringstream", os.str() == "pi=3.25 n=42", os.str());
    std::string fm = std::format("{:>5}|{:.2f}|{:#x}", 42, 1.5, 255);
    check("std::format", fm == "   42|1.50|0xff", fm);

    // threads, mutex, condition_variable, atomics
    std::mutex mx;
    std::condition_variable cv;
    bool ready = false;
    std::atomic<int> sum { 0 };
    std::vector<std::thread> ts;
    for (int t = 0; t < 4; t++) {
        ts.emplace_back([&, t] {
            {
                std::unique_lock<std::mutex> lk(mx);
                cv.wait(lk, [&] { return ready; });
            }
            for (int i = 0; i < 1000; i++) {
                sum += t + 1;
            }
        });
    }
    {
        std::lock_guard<std::mutex> lk(mx);
        ready = true;
    }
    cv.notify_all();
    for (auto& t : ts) {
        t.join();
    }
    check("thread/mutex/condvar/atomic", sum == 10000, std::to_string(sum.load()));

    // timed wait + steady_clock
    auto t0 = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    check("sleep_for/steady_clock", ms >= 15 && ms < 200, std::to_string(ms) + " ms");
    {
        // system_clock must have sub-second resolution; timed condvar wait must time out
        auto s0 = std::chrono::system_clock::now();
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        auto sms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now() - s0).count();
        check("system_clock", sms >= 25 && sms < 300, std::to_string(sms) + " ms");
        std::mutex m2;
        std::condition_variable cv2;
        std::unique_lock<std::mutex> lk(m2);
        auto w0 = std::chrono::steady_clock::now();
        bool to = cv2.wait_for(lk, std::chrono::milliseconds(40)) == std::cv_status::timeout;
        auto wms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - w0).count();
        check("condvar wait_for", to && wms >= 30 && wms < 400, std::to_string(wms) + " ms");
    }

    // thread_local
    static thread_local int tl = 7;
    int other = 0;
    std::thread([&] { other = tl + 1; }).join();
    check("thread_local", other == 8);

    // file I/O through Open C
    FILE* fp = std::fopen("C:\\data\\cxxtest.txt", "w");
    if (fp) {
        std::fputs("hello", fp);
        std::fclose(fp);
    }
    check("fopen", fp != nullptr);

    g_log += g_fail ? std::format("{} FAILED\n", g_fail) : std::string("ALL PASSED\n");
    return g_log.c_str();
}
