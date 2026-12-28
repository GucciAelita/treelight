#include "scanner.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <condition_variable>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

std::string Node::path() const
{
    if (!parent)
        return name;
    std::string p = parent->path();
    if (p.empty() || p.back() != '/')
        p += '/';
    return p + name;
}

bool isPathUnder(const std::string &child, const std::string &parent)
{
    if (parent == "/")
        return !child.empty() && child[0] == '/';
    return child.compare(0, parent.size(), parent) == 0 && (child.size() == parent.size() || child[parent.size()] == '/');
}

// mountinfo writes spaces and the like as \040
static std::string unescapeMount(const std::string &s)
{
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 3 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '7') {
            out.push_back(static_cast<char>(std::strtol(s.substr(i + 1, 3).c_str(), nullptr, 8)));
            i += 3;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::vector<MountEntry> readMounts()
{
    std::ifstream f("/proc/self/mountinfo");
    std::map<std::string, MountEntry> byPoint; // a later mount on the same point hides the earlier one
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream ss(line);
        std::string id, parent, device, root, point, field, fstype, source;
        ss >> id >> parent >> device >> root >> point;
        while (ss >> field && field != "-") { }
        ss >> fstype >> source;
        const std::string p = unescapeMount(point);
        byPoint[p] = {p, unescapeMount(root), fstype, unescapeMount(source), device};
    }
    std::vector<MountEntry> out;
    for (auto &kv : byPoint)
        out.push_back(kv.second);
    return out;
}

bool containsMount(const std::string &path)
{
    for (const auto &m : readMounts())
        if (isPathUnder(m.point, path))
            return true;
    return false;
}

// Mount points below `root` that must not be entered: other drives, plus bind
// mounts that would count the same files twice. Other btrfs subvolumes of the
// same partition (such as /home) are part of the drive and are kept.
static std::set<std::string> mountsToSkip(const std::string &root)
{
    std::set<std::string> skip;
    std::vector<MountEntry> mounts = readMounts();
    const MountEntry *base = nullptr;
    for (const auto &m : mounts)
        if (isPathUnder(root, m.point) && (!base || m.point.size() > base->point.size()))
            base = &m;
    if (!base)
        return skip;

    std::vector<const MountEntry *> below;
    for (const auto &m : mounts)
        if (m.point != root && isPathUnder(m.point, root))
            below.push_back(&m);
    std::sort(below.begin(), below.end(), [](auto a, auto b) { return a->point.size() < b->point.size(); });

    std::vector<const MountEntry *> kept{base};
    for (const MountEntry *m : below) {
        if (m->device != base->device) {
            skip.insert(m->point);
            continue;
        }
        bool duplicate = false;
        for (const MountEntry *k : kept) {
            if (isPathUnder(m->root, k->root)) {
                std::string rel = k->root == "/" ? m->root : m->root.substr(k->root.size());
                std::string other = k->point == "/" ? rel : k->point + rel;
                if (other.empty())
                    other = "/";
                if (other != m->point && isPathUnder(other, root))
                    duplicate = true;
            } else if (isPathUnder(k->root, m->root)) {
                duplicate = true;
            }
        }
        if (duplicate)
            skip.insert(m->point);
        else
            kept.push_back(m);
    }
    return skip;
}

std::string extensionOf(const std::string &name)
{
    const size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 == name.size() || name.size() - dot > 12)
        return {};
    std::string ext = name.substr(dot);
    bool digits = true;
    for (size_t i = 1; i < ext.size(); ++i) {
        const unsigned char c = ext[i];
        if (c == ' ')
            return {};
        if (!std::isdigit(c))
            digits = false;
        ext[i] = static_cast<char>(std::tolower(c));
    }
    if (digits) // libfoo.so.6.2 is still a library
        return name.find(".so.") != std::string::npos ? ".so" : std::string();
    return ext;
}

namespace
{
struct Job {
    Node *node;
    std::string path;
};
struct Link {
    uint64_t dev, ino;
    Node *node;
};

void readFolder(const Job &job, const std::set<std::string> &skip, ScanProgress &progress, std::vector<Job> &found, std::vector<Link> &links)
{
    Node *node = job.node;
    const int fd = open(job.path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    DIR *dir = fd >= 0 ? fdopendir(fd) : nullptr;
    if (!dir) {
        if (fd >= 0)
            close(fd);
        node->flags |= Node::Unreadable;
        progress.unreadable++;
        return;
    }
    uint64_t files = 0, alloc = 0;
    while (!progress.cancel) {
        const dirent *ent = readdir(dir);
        if (!ent)
            break;
        const char *n = ent->d_name;
        if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0)))
            continue;
        struct stat st;
        if (fstatat(fd, n, &st, AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT) != 0)
            continue;
        Node *c = new Node;
        c->parent = node;
        c->name = n;
        c->mtime = st.st_mtime;
        c->alloc = static_cast<uint64_t>(st.st_blocks) * 512;
        if (S_ISDIR(st.st_mode)) {
            c->flags = Node::Dir;
            std::string sub = job.path;
            if (sub.back() != '/')
                sub += '/';
            sub += n;
            if (skip.count(sub)) {
                c->flags |= Node::OtherDrive;
                c->alloc = 0;
            } else {
                found.push_back({c, std::move(sub)});
            }
        } else {
            c->size = static_cast<uint64_t>(st.st_size);
            if (S_ISLNK(st.st_mode))
                c->flags = Node::Link;
            else if (!S_ISREG(st.st_mode))
                c->flags = Node::Special;
            else if (st.st_nlink > 1)
                links.push_back({static_cast<uint64_t>(st.st_dev), static_cast<uint64_t>(st.st_ino), c});
            ++files;
            alloc += c->alloc;
        }
        node->children.push_back(c);
    }
    closedir(dir);
    progress.files += files;
    progress.alloc += alloc;
}

void total(Node *n)
{
    for (Node *c : n->children) {
        if (c->isDir()) {
            total(c);
            n->folders += 1 + c->folders;
            n->files += c->files;
        } else {
            n->files += 1;
        }
        n->size += c->size;
        n->alloc += c->alloc;
        n->mtime = std::max(n->mtime, c->mtime);
    }
    std::sort(n->children.begin(), n->children.end(), [](const Node *a, const Node *b) { return a->alloc > b->alloc; });
    for (uint32_t i = 0; i < n->children.size(); ++i)
        n->children[i]->row = i;
}
}

std::unique_ptr<Node> scanTree(const std::string &rootPath, ScanProgress &progress, unsigned threads)
{
    char resolved[PATH_MAX];
    if (!realpath(rootPath.c_str(), resolved))
        return nullptr;
    struct stat st;
    if (stat(resolved, &st) != 0 || !S_ISDIR(st.st_mode))
        return nullptr;

    auto root = std::make_unique<Node>();
    root->name = resolved;
    root->flags = Node::Dir;
    root->mtime = st.st_mtime;
    root->alloc = static_cast<uint64_t>(st.st_blocks) * 512;

    const std::set<std::string> skip = mountsToSkip(resolved);
    if (!threads)
        threads = std::clamp(std::thread::hardware_concurrency(), 2u, 32u);

    std::mutex mutex;
    std::condition_variable wake;
    std::vector<Job> stack{{root.get(), resolved}};
    size_t busy = 0;
    std::vector<std::vector<Link>> links(threads);

    auto worker = [&](unsigned id) {
        std::vector<Job> found;
        std::unique_lock<std::mutex> lock(mutex);
        while (true) {
            wake.wait(lock, [&] { return !stack.empty() || busy == 0; });
            if (stack.empty())
                break;
            Job job = std::move(stack.back());
            stack.pop_back();
            ++busy;
            lock.unlock();
            found.clear();
            if (!progress.cancel)
                readFolder(job, skip, progress, found, links[id]);
            lock.lock();
            --busy;
            for (auto &j : found) {
                stack.push_back(std::move(j));
                wake.notify_one();
            }
            if (stack.empty() && busy == 0)
                wake.notify_all();
        }
    };
    std::vector<std::thread> pool;
    for (unsigned i = 0; i < threads; ++i)
        pool.emplace_back(worker, i);
    for (auto &t : pool)
        t.join();
    if (progress.cancel)
        return nullptr;

    // A file with several hard links takes its space only once.
    std::vector<std::pair<Link, std::string>> all;
    for (const auto &v : links)
        for (const auto &l : v)
            all.push_back({l, l.node->path()});
    std::sort(all.begin(), all.end(), [](const auto &a, const auto &b) {
        if (a.first.dev != b.first.dev)
            return a.first.dev < b.first.dev;
        if (a.first.ino != b.first.ino)
            return a.first.ino < b.first.ino;
        return a.second < b.second;
    });
    for (size_t i = 1; i < all.size(); ++i) {
        if (all[i].first.dev == all[i - 1].first.dev && all[i].first.ino == all[i - 1].first.ino) {
            all[i].first.node->alloc = 0;
            all[i].first.node->flags |= Node::HardlinkCopy;
        }
    }
    total(root.get());
    return root;
}
