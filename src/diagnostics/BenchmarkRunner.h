#pragma once

#include <QString>

class QGuiApplication;

namespace remote {

struct BenchmarkOptions {
    QString profileId;
    int width = 1920;
    int height = 1080;
    int durationSeconds = 20;
};

int listBenchmarkProfiles();
int runBenchmark(QGuiApplication &app, const BenchmarkOptions &options);

} // namespace remote
