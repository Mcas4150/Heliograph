#pragma once

#include "HeliosHub.h"
#include "PointRing.h"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace cerberus
{
    // Pulls laser points from a ring on its own thread and streams them to one Helios DAC
    // (USB or IDN network), claimed from a HeliosHub. Enable/PPS are read from atomics so
    // the audio thread never talks to the DAC.
    class HeliosStreamer
    {
    public:
        // Busy: its DAC (or every DAC) is in use by another streamer. NotFound / Unassigned: only with a required selection.
        enum class State { Off, Scanning, Connected, NoDevice, Error, Busy, NotFound, Unassigned };

        HeliosStreamer (PointRing& source, std::atomic<float>* enabledParam, std::atomic<float>* ppsParam, HeliosHub& hub);
        ~HeliosStreamer();

        void start();
        void stop();

        State getState() const noexcept      { return state.load(); }
        int   getNumDevices() const noexcept { return numDevices.load(); }

        // Labels of the DACs found by the last scan ("Name", or "Name (#n)" when names repeat).
        std::vector<std::string> getDeviceNames() const;
        std::string getActiveDeviceName() const;

        // Empty = first free device. Matched against getDeviceNames() labels; a label that is not there falls back to the first free
        // device, unless a selection is required (several projectors in one app: only ever the assigned one).
        void setSelectedDevice (const std::string& label);
        void setRequireSelection (bool required) noexcept { exact = required; }
        bool requiresSelection() const noexcept           { return exact.load(); }

        // Close and re-scan (for hot-plugged DACs).
        void requestRescan() noexcept { rescan = true; }

    private:
        void run();
        void sleepMs (int ms);

        PointRing& ring;
        std::atomic<float>* enabled;
        std::atomic<float>* pps;
        std::atomic<State> state { State::Off };
        std::atomic<bool> exact { false };
        HeliosHub& hub;
        std::atomic<int> numDevices { 0 };
        std::atomic<bool> rescan { false };
        std::atomic<bool> stopFlag { false };

        std::thread thread;
        std::mutex sleepMutex;
        std::condition_variable sleepCv;

        mutable std::mutex lock;
        std::vector<std::string> deviceNames;
        std::string selected, activeName;
    };
}
