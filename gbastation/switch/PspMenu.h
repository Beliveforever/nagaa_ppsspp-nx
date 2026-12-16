#pragma once

// Keep C++ containers and ImGui objects out of the isolated menu link boundary.
struct WoPspMenu {
    void *context, *history;
    int (*capacity)(void *, int);
    bool (*entry)(void *, int, int, const char **, const char **, const char **);
    void (*rename)(void *, int, int, const char *);
    void (*expand)(void *, int);
    void (*erase)(void *, int, int);
    int points;
    unsigned long long historyBytes, sharedBytes;
    int measuredPoints;
    bool direct, saveOnExit;
    const char *binding;
    double (*age)(void *, int);
    const unsigned char *(*preview)(void *, int);
    static constexpr int width = 320, height = 180;
    static constexpr int stride = 10000;
};
