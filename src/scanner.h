#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct Node {
    enum Flag : uint8_t { Dir = 1, Link = 2, Unreadable = 4, HardlinkCopy = 8, OtherDrive = 16, Special = 32 };

    Node *parent = nullptr;
    std::string name; // raw file name bytes; the scan root holds its full path
    std::vector<Node *> children;
    uint64_t size = 0; // file length (folders: sum of the files inside)
    uint64_t alloc = 0; // space actually taken on disk
    int64_t mtime = 0; // folders: newest change anywhere inside
    uint32_t files = 0;
    uint32_t folders = 0;
    uint32_t row = 0; // position inside parent->children
    uint8_t flags = 0;

    Node() = default;
    Node(const Node &) = delete;
    Node &operator=(const Node &) = delete;
    ~Node()
    {
        for (Node *c : children)
            delete c;
    }

    bool isDir() const { return flags & Dir; }
    std::string path() const;
};

struct ScanProgress {
    std::atomic<uint64_t> files{0};
    std::atomic<uint64_t> alloc{0};
    std::atomic<uint64_t> unreadable{0};
    std::atomic<bool> cancel{false};
};

struct MountEntry {
    std::string point, root, fstype, source, device;
};

std::vector<MountEntry> readMounts();
bool isPathUnder(const std::string &child, const std::string &parent);
// True if something is mounted at `path` or anywhere below it.
bool containsMount(const std::string &path);
// Extension in lower case including the dot, or an empty string.
std::string extensionOf(const std::string &name);
// Scans a folder with several threads. Returns nullptr if cancelled or unreadable.
std::unique_ptr<Node> scanTree(const std::string &rootPath, ScanProgress &progress, unsigned threads = 0);
