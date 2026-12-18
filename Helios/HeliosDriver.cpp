// The Helios SDK behind the hub's DacDriver, and the process-wide hub.
#include "HeliosHub.h"
#include "HeliosDac.h"

namespace cerberus
{
namespace
{
    static_assert (sizeof (DacPoint) == sizeof (HeliosPointHighRes), "DacPoint is passed to the SDK as HeliosPointHighRes");

    class HeliosSdkDriver : public DacDriver
    {
    public:
        std::vector<std::string> open() override
        {
            std::vector<std::string> names;
            const int n = dac.OpenDevices();
            for (int i = 0; i < n; ++i)
            {
                char name[33] = {};
                dac.GetName ((unsigned) i, name);
                std::string s (name);
                while (! s.empty() && (s.back() == ' ' || s.back() == '\n' || s.back() == '\r')) s.pop_back();
                names.push_back (s.empty() ? "Helios" : s);
            }
            return names;
        }
        int status (int device) override { return dac.GetStatus ((unsigned) device); }
        int write (int device, int pps, DacPoint* points, int count) override
        {
            return dac.WriteFrameHighResolution ((unsigned) device, (unsigned) pps, HELIOS_FLAGS_DEFAULT,
                                                 reinterpret_cast<HeliosPointHighRes*> (points), (unsigned) count);
        }
        void stop (int device) override { dac.Stop ((unsigned) device); }

    private:
        HeliosDac dac;   // its destructor closes the devices
    };
}

HeliosHub& sharedHeliosHub()
{
    static HeliosHub hub ([] { return std::unique_ptr<DacDriver> (new HeliosSdkDriver()); });
    return hub;
}
}
