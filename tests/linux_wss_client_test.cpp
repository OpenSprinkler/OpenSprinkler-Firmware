#include <tiny_websockets/client.hpp>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>
#include <dirent.h>

static int descriptors() {
    DIR *directory = opendir("/proc/self/fd");
    if (!directory) return -1;
    int count = 0;
    while (readdir(directory)) ++count;
    closedir(directory);
    return count;
}

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    std::signal(SIGPIPE, SIG_IGN);
    const bool expected = std::atoi(argv[3]) != 0;
    std::string roots;
    const bool repeat = argc > 4 && std::string(argv[4]) == "repeat";
    if (argc > 4 && !repeat) {
        std::ifstream file(argv[4]);
        roots.assign(std::istreambuf_iterator<char>(file), {});
    }
    int messages = 0;
    websockets::WebsocketsClient client;
    client.onMessage([&](websockets::WebsocketsMessage message) {
        if (message.data() == "first" || message.data() == "second") ++messages;
    });
    const auto started = std::chrono::steady_clock::now();
    const int before = descriptors();
    bool connected = false;
    for (int i = 0; i < (repeat ? 50 : 1); ++i) {
        connected = client.connectSecure(argv[1], std::atoi(argv[2]), "/test-only", roots.empty() ? nullptr : roots.c_str());
        if (connected != expected) return 1;
        if (repeat && (client.available() || descriptors() != before)) return 1;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    std::cout << "connected=" << connected << " setup_ms=" << elapsed << '\n';
    if (connected != expected) return 1;
    if (!connected) return client.available() ? 1 : 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (messages < 2 && std::chrono::steady_clock::now() < deadline && client.available()) {
        client.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    client.close();
    return messages == 2 ? 0 : 1;
}
