#pragma once

// One owner of the Helios DACs for a whole process. The Helios SDK opens every DAC it finds at once, so two independent openers (two
// plugin instances in a host, two lasers in Cerberus Composer) cannot each have their own. The hub opens them once, and every
// HeliosStreamer joins it and claims one device, which it alone writes to from its own thread.
//
// Standard library only (the SDK sits behind DacDriver, in HeliosDriver.cpp), so the hub and the streamer are tested without hardware.
// Streamer threads call join / claim / release / leave; none of this is ever called from the audio thread.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace cerberus
{
    struct DacPoint { std::uint16_t x = 0, y = 0, r = 0, g = 0, b = 0; };

    // The open devices. Destroying it closes them. Calls for different devices may come from different threads at once.
    class DacDriver
    {
    public:
        virtual ~DacDriver() = default;
        virtual std::vector<std::string> open() = 0;                     // the devices' names, in index order; empty = none found
        virtual int status (int device) = 0;                             // 1 = ready for a frame, 0 = not yet, < 0 = error
        virtual int write (int device, int pps, DacPoint* points, int count) = 0;   // < 0 = error
        virtual void stop (int device) = 0;
    };

    class HeliosHub
    {
    public:
        using Factory = std::function<std::unique_ptr<DacDriver>()>;
        enum class Join { Joined, NoDevice, Closing };
        enum class Claim { Ok, Busy, NotFound, Failed, Unassigned };
        struct ClaimResult { Claim result = Claim::Unassigned; int device = -1; };

        explicit HeliosHub (Factory f) : factory (std::move (f)) {}

        // Replaces the driver (tests). Only while no streamer is joined.
        void setDriverFactory (Factory f)
        {
            std::lock_guard<std::mutex> g (lock);
            if (users > 0)
                return;
            factory = std::move (f);
            lastEmptyScan = {};
            publish ({});
        }

        // Joins the open set of devices, opening it first if need be (slow: it scans USB and the network). Closing = a rescan is waiting
        // for the others to let go; try again shortly.
        Join join()
        {
            std::lock_guard<std::mutex> g (lock);
            if (rescan && users > 0)
                return Join::Closing;
            if (driver == nullptr && ! openLocked())
                return Join::NoDevice;
            ++users;
            return Join::Joined;
        }

        // Lets go of every claim of `who` and leaves; the last one out closes the devices.
        void leave (const void* who)
        {
            std::lock_guard<std::mutex> g (lock);
            for (auto& s : slots)
            {
                if (s.owner == who) s.owner = nullptr;
                if (s.wantedBy == who) s.wantedBy = nullptr;
            }
            if (users > 0 && --users == 0)
                closeLocked();
        }

        // Claims a device for a joined streamer: the one labelled `wanted`, or (empty label, or a label that is not there and not `exact`)
        // the first free one. With `exact`, only the named device will do and an empty label claims nothing: content never lands on a
        // projector it was not assigned to. An explicit choice takes a device from a streamer that only has it as "first free": the
        // answer is Busy until that one has let go. A streamer may hold its old device until it calls release().
        ClaimResult claim (const void* who, const std::string& wanted, bool exact)
        {
            std::lock_guard<std::mutex> g (lock);
            for (auto& s : slots)
                if (s.wantedBy == who) s.wantedBy = nullptr;
            if (! wanted.empty())
            {
                const auto it = std::find (labels.begin(), labels.end(), wanted);
                if (it != labels.end())
                {
                    const int i = (int) (it - labels.begin());
                    auto& s = slots[(size_t) i];
                    if (s.failed)
                        return { Claim::Failed, -1 };
                    if (s.owner == nullptr || s.owner == who)
                    {
                        s.owner = who;
                        s.automatic = false;
                        return { Claim::Ok, i };
                    }
                    if (s.automatic)
                        s.wantedBy = who;
                    return { Claim::Busy, -1 };
                }
                if (exact)
                    return { Claim::NotFound, -1 };
            }
            else if (exact)
                return { Claim::Unassigned, -1 };

            for (int pass = 0; pass < 2; ++pass)   // keep the device already held, else the first free one
                for (int i = 0; i < (int) slots.size(); ++i)
                {
                    auto& s = slots[(size_t) i];
                    if (s.failed || s.wantedBy != nullptr || (pass == 0 ? s.owner != who : s.owner != nullptr))
                        continue;
                    s.owner = who;
                    s.automatic = true;
                    return { Claim::Ok, i };
                }
            const bool allFailed = std::all_of (slots.begin(), slots.end(), [] (const Slot& s) { return s.failed; });
            return { allFailed ? Claim::Failed : Claim::Busy, -1 };
        }

        void release (const void* who, int device)
        {
            std::lock_guard<std::mutex> g (lock);
            if (device >= 0 && device < (int) slots.size() && slots[(size_t) device].owner == who)
                slots[(size_t) device].owner = nullptr;
        }

        // A device that errored is left alone until the set is reopened (a rescan, or the last streamer leaving).
        void markFailed (int device)
        {
            std::lock_guard<std::mutex> g (lock);
            if (device >= 0 && device < (int) slots.size())
                slots[(size_t) device].failed = true;
        }

        // Only for a joined streamer, and only for a device it has claimed: the set stays open while anyone is joined.
        DacDriver& io() noexcept { return *driver; }

        // Asks every streamer to let go so the devices can be closed and found again (all outputs pause for a moment).
        void requestRescan()
        {
            std::lock_guard<std::mutex> g (lock);
            lastEmptyScan = {};
            if (users > 0)
                rescan = true;
        }
        bool rescanPending() const noexcept { return rescan.load(); }

        // Looks for DACs without using one: a rescan if streamers have them open, else open and close. Blocking.
        void refresh()
        {
            std::lock_guard<std::mutex> g (lock);
            lastEmptyScan = {};
            if (users > 0)
                rescan = true;
            else if (openLocked())
                closeLocked();
        }

        // The labels of the last scan ("Name", or "Name (#n)" when names repeat). Never waits for a scan in progress.
        std::vector<std::string> knownDevices() const
        {
            std::lock_guard<std::mutex> g (namesLock);
            return known;
        }

    private:
        struct Slot { const void* owner = nullptr; const void* wantedBy = nullptr; bool automatic = false, failed = false; };
        using Clock = std::chrono::steady_clock;

        bool openLocked()
        {
            if (lastEmptyScan != Clock::time_point() && Clock::now() - lastEmptyScan < std::chrono::milliseconds (900))
                return false;   // several streamers waiting for a DAC share one scan a second
            auto d = factory != nullptr ? factory() : nullptr;
            auto base = d != nullptr ? d->open() : std::vector<std::string>();
            if (base.empty())
            {
                lastEmptyScan = Clock::now();
                publish ({});
                return false;
            }
            labels.clear();
            for (size_t i = 0; i < base.size(); ++i)
            {
                const auto copies = std::count (base.begin(), base.end(), base[i]);
                labels.push_back (copies > 1 ? base[i] + " (#" + std::to_string (i + 1) + ")" : base[i]);
            }
            slots.assign (labels.size(), Slot());
            driver = std::move (d);
            lastEmptyScan = {};
            publish (labels);
            return true;
        }

        void closeLocked()
        {
            driver.reset();
            labels.clear();
            slots.clear();
            rescan = false;
        }

        void publish (const std::vector<std::string>& v)
        {
            std::lock_guard<std::mutex> g (namesLock);
            known = v;
        }

        std::mutex lock;                 // everything below, held through a scan
        Factory factory;
        std::unique_ptr<DacDriver> driver;
        std::vector<std::string> labels;
        std::vector<Slot> slots;
        int users = 0;
        std::atomic<bool> rescan { false };
        Clock::time_point lastEmptyScan {};

        mutable std::mutex namesLock;
        std::vector<std::string> known;
    };

    // The process's hub over the Helios SDK (HeliosDriver.cpp).
    HeliosHub& sharedHeliosHub();
}
