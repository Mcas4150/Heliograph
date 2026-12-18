#include "HeliosStreamer.h"

#include <algorithm>
#include <chrono>

namespace cerberus
{
namespace
{
    constexpr int minPps = 7, maxPps = 0xFFFF;   // the SDK's limits for USB DACs
}

HeliosStreamer::HeliosStreamer (PointRing& source, std::atomic<float>* enabledParam, std::atomic<float>* ppsParam, HeliosHub& hubToUse)
    : ring (source), enabled (enabledParam), pps (ppsParam), hub (hubToUse)
{
}

HeliosStreamer::~HeliosStreamer()
{
    stop();
}

void HeliosStreamer::start()
{
    if (! thread.joinable())
    {
        stopFlag = false;
        thread = std::thread ([this] { run(); });
    }
}

void HeliosStreamer::stop()
{
    {
        std::lock_guard<std::mutex> g (sleepMutex);
        stopFlag = true;
    }
    sleepCv.notify_all();
    if (thread.joinable())
        thread.join();
}

void HeliosStreamer::sleepMs (int ms)
{
    std::unique_lock<std::mutex> lk (sleepMutex);
    sleepCv.wait_for (lk, std::chrono::milliseconds (ms), [this] { return stopFlag.load(); });
}

std::vector<std::string> HeliosStreamer::getDeviceNames() const
{
    std::lock_guard<std::mutex> g (lock);
    return deviceNames;
}

std::string HeliosStreamer::getActiveDeviceName() const
{
    std::lock_guard<std::mutex> g (lock);
    return activeName;
}

void HeliosStreamer::setSelectedDevice (const std::string& label)
{
    std::lock_guard<std::mutex> g (lock);
    selected = label;
}

void HeliosStreamer::run()
{
    constexpr int maxFrame = 4000;
    std::vector<LaserPoint> in ((size_t) 16384);
    std::vector<DacPoint> out ((size_t) maxFrame);

    auto toU16 = [] (float v) { return (std::uint16_t) std::clamp (v * 65535.0f, 0.0f, 65535.0f); };
    auto flush = [&] { while (ring.pop (in.data(), (int) in.size()) > 0) {} };

    bool joined = false;
    int device = -1;

    auto publishActive = [this] (int index)
    {
        std::lock_guard<std::mutex> g (lock);
        activeName = index >= 0 && index < (int) deviceNames.size() ? deviceNames[(size_t) index] : std::string();
    };

    // Stops this streamer's own output and leaves the hub (other streamers' devices are not touched).
    auto leave = [&]
    {
        if (! joined)
            return;
        if (device >= 0)
            hub.io().stop (device);
        hub.leave (this);
        joined = false;
        device = -1;
        publishActive (-1);
    };

    auto forgetDevices = [this]
    {
        numDevices = 0;
        std::lock_guard<std::mutex> g (lock);
        deviceNames.clear();
    };

    while (! stopFlag)
    {
        const bool on = enabled->load() >= 0.5f;
        if (rescan.exchange (false) && on)
            hub.requestRescan();

        if (! on)
        {
            leave();
            forgetDevices();
            state = State::Off;
            sleepMs (50);
            continue;
        }

        if (joined && hub.rescanPending())
            leave();

        if (! joined)
        {
            if (const auto s = state.load(); s != State::Error && s != State::NotFound && s != State::Busy)
                state = State::Scanning;
            const auto result = hub.join();
            if (result == HeliosHub::Join::Closing)
            {
                sleepMs (10);
                continue;
            }
            if (result == HeliosHub::Join::NoDevice)
            {
                forgetDevices();
                state = State::NoDevice;
                sleepMs (1000);
                continue;
            }
            joined = true;
            const auto names = hub.knownDevices();
            numDevices = (int) names.size();
            std::lock_guard<std::mutex> g (lock);
            deviceNames = names;
        }

        std::string wanted;
        {
            std::lock_guard<std::mutex> g (lock);
            wanted = selected;
        }
        const auto claim = hub.claim (this, wanted, exact.load());

        if (claim.device != device)
        {
            if (device >= 0)
            {
                hub.io().stop (device);
                hub.release (this, device);
            }
            device = claim.device;
            publishActive (device);
            flush();
        }

        if (device < 0)
        {
            switch (claim.result)
            {
                case HeliosHub::Claim::Busy:       state = State::Busy;       sleepMs (20); break;
                case HeliosHub::Claim::Unassigned: state = State::Unassigned; sleepMs (50); break;
                // Leaving lets the set close when nobody else uses it, so the next join looks for the missing DAC again.
                case HeliosHub::Claim::NotFound:   state = State::NotFound;   leave(); sleepMs (500); break;
                case HeliosHub::Claim::Failed:     state = State::Error;      leave(); sleepMs (500); break;
                case HeliosHub::Claim::Ok:         break;
            }
            continue;
        }

        const int ready = hub.io().status (device);
        if (ready < 0)
        {
            state = State::Error;
            hub.markFailed (device);
            leave();
            sleepMs (500);
            continue;
        }
        state = State::Connected;

        const int rate = std::clamp ((int) pps->load(), minPps, maxPps);
        const int want = std::clamp (rate / 50, 64, maxFrame); // ~20 ms per frame

        // Keep latency bounded: if we've fallen behind, discard the oldest points.
        if (ring.available() > want * 4)
            for (int excess = ring.available() - want * 2; excess > 0; )
            {
                const int popped = ring.pop (in.data(), std::min (excess, (int) in.size()));
                if (popped <= 0) break;
                excess -= popped;
            }

        if (ready != 1 || ring.available() < want)
        {
            sleepMs (1);
            continue;
        }

        const int n = ring.pop (in.data(), want);
        for (int i = 0; i < n; ++i)
        {
            const auto& p = in[(size_t) i];
            auto& o = out[(size_t) i];
            o.x = toU16 (p.x * 0.5f + 0.5f);
            o.y = toU16 (p.y * 0.5f + 0.5f);
            o.r = toU16 (p.r);
            o.g = toU16 (p.g);
            o.b = toU16 (p.b);
        }

        if (hub.io().write (device, rate, out.data(), n) < 0)
        {
            state = State::Error;
            hub.markFailed (device);
            leave();
            sleepMs (500);
        }
    }

    leave();
}
}
