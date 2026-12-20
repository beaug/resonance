#pragma once
#include <QByteArray>
#include <QString>
#include <memory>

// Mono inference. Parsing, allocation and warm-up run before JACK activation.
struct Nam {
    virtual ~Nam() = default;
    virtual float process(float x) = 0;
    virtual void reset() = 0;
    int rate=48000;
    float trim=1;
    float warmUp();
    QString architecture;
    static constexpr int maxBytes=4*1024*1024;
    static std::unique_ptr<Nam> load(const QByteArray &data,QString &error);
};
