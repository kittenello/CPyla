#include <chrono>
#include <condition_variable>
#include <mutex>
#include <pybind11/pybind11.h>
namespace py = pybind11;

class Joystick {
    std::mutex mutex;
    std::condition_variable changed;
    std::chrono::steady_clock::time_point submitted;
    double x = 0, y = 0;
    bool pending = false, stopping = false, active = false;

  public:
    void move(double dx, double dy) {
        std::lock_guard lock(mutex);
        if (stopping)
            return;
        x = dx;
        y = dy;
        submitted = std::chrono::steady_clock::now();
        pending = true;
        changed.notify_one();
    }
    void cancel(bool stop) {
        py::gil_scoped_release release;
        std::unique_lock lock(mutex);
        pending = false;
        stopping |= stop;
        changed.notify_all();
        changed.wait(lock, [this] { return !active; });
    }
    void run(py::function send) {
        using namespace std::chrono_literals;
        py::gil_scoped_release release;
        std::unique_lock lock(mutex);
        while (true) {
            changed.wait(lock, [this] { return pending || stopping; });
            if (stopping)
                break;
            pending = false;
            if (std::chrono::steady_clock::now() - submitted > 150ms)
                continue;
            active = true;
            double dx = x, dy = y;
            lock.unlock();
            {
                py::gil_scoped_acquire acquire;
                try {
                    send(dx, dy);
                } catch (py::error_already_set &e) {
                    e.discard_as_unraisable("joystick");
                }
            }
            lock.lock();
            active = false;
            changed.notify_all();
        }
    }
};

void bind_input(py::module_ &m) {
    py::class_<Joystick>(m, "Joystick")
        .def(py::init<>())
        .def("move", &Joystick::move)
        .def("cancel", &Joystick::cancel)
        .def("run", &Joystick::run);
}
