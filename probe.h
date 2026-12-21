#pragma once
#include "jack_api.h"
#include <QStringList>
#include <atomic>
#include <memory>
#include <vector>

#ifdef _WIN32
class WinInputProbe;
#endif

// Temporary input-only client. The callback publishes peaks, never samples.
class InputProbe {
#ifdef _WIN32
    std::unique_ptr<WinInputProbe> winProbe;
#else
    struct Meter {
        Port *port=nullptr;
        std::atomic<float> peak{0};
    };
    Client *client=nullptr;
    std::unique_ptr<Meter[]> meters;
    int count=0;
    std::atomic<bool> lost{false};
    std::atomic<unsigned> blocks{0};
    int process(Frames n);
#endif
public:
    ~InputProbe();
    QString start(const QStringList &sources);
    float takePeak(int index);
    bool disconnected() const;
    unsigned callbacks() const;
};

struct Reading {
    float quiet=0, playing=0;
    int hits=0;
    void add(float peak,bool play);
};
int strongestInput(const std::vector<Reading> &readings);
