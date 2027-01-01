// SPDX-License-Identifier: GPL-2.0-only
// prof PID SECONDS: where each thread of a program spends its time (root): some 1000 samples a second of each. Prints "thread address samples",
// the address within the program's file (for nm or addr2line on the one that is not stripped), k: in the kernel, l: in a library (after it: where it was called from, if that is the program).
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

struct Map {
  uint64_t lo, hi, off;
  std::string file;
};

int main(int argc, char **argv) {
  if (argc < 3)
    return std::fprintf(stderr, "prof PID SECONDS\n"), 2;
  const std::string proc = std::string("/proc/") + argv[1];
  const std::string exe = std::filesystem::read_symlink(proc + "/exe").string();
  std::vector<Map> maps;
  std::ifstream in(proc + "/maps");
  for (std::string l; std::getline(in, l);) {
    Map m;
    char perm[8] = {0}, file[512] = {0};
    if (std::sscanf(l.c_str(), "%lx-%lx %7s %lx %*s %*s %511s", &m.lo, &m.hi, perm, &m.off, file) >= 4 && perm[2] == 'x')
      m.file = file, maps.push_back(m);
  }
  struct Ev {
    int fd;
    std::string name;
    perf_event_mmap_page *p;
    std::map<std::string, int> n;
  };
  std::vector<Ev> ev;
  constexpr size_t kPages = 64;
  const size_t page = static_cast<size_t>(getpagesize());
  for (const auto &t : std::filesystem::directory_iterator(proc + "/task")) {
    perf_event_attr a{};
    a.size = sizeof a, a.type = PERF_TYPE_HARDWARE, a.config = PERF_COUNT_HW_CPU_CYCLES;
    a.freq = 1, a.sample_freq = 999, a.sample_type = PERF_SAMPLE_IP | PERF_SAMPLE_REGS_USER, a.sample_regs_user = 1ull << 30; // (x30: who called, where a library's function calls nothing itself)
    const int fd = static_cast<int>(syscall(SYS_perf_event_open, &a, std::atoi(t.path().filename().c_str()), -1, -1, 0));
    if (fd < 0) {
      std::perror("perf_event_open");
      continue;
    }
    void *m = mmap(nullptr, (1 + kPages) * page, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED)
      continue;
    std::string name;
    std::getline(std::ifstream(t.path() / "comm"), name);
    for (char &c : name)
      c = c == ' ' ? '_' : c;
    ev.push_back({fd, name, static_cast<perf_event_mmap_page *>(m), {}});
  }
  for (int i = 0; i < 20 * std::atoi(argv[2]); i++) {
    usleep(50000);
    for (Ev &e : ev) {
      const uint64_t head = __atomic_load_n(&e.p->data_head, __ATOMIC_ACQUIRE);
      uint64_t tail = e.p->data_tail;
      const uint8_t *d = reinterpret_cast<const uint8_t *>(e.p) + page;
      const size_t size = kPages * page;
      const auto get = [&](uint64_t at, void *to, size_t n) {
        for (size_t k = 0; k < n; k++)
          static_cast<uint8_t *>(to)[k] = d[(at + k) % size];
      };
      while (tail < head) {
        perf_event_header h;
        get(tail, &h, sizeof h);
        if (h.type == PERF_RECORD_SAMPLE) {
          uint64_t ip, abi = 0, from = 0;
          get(tail + sizeof h, &ip, 8), get(tail + sizeof h + 8, &abi, 8);
          if (abi)
            get(tail + sizeof h + 16, &from, 8);
          std::ostringstream s;
          if (ip >> 63)
            s << "k " << std::hex << ip;
          else
            for (const Map &m : maps)
              if (ip >= m.lo && ip < m.hi)
              {
                s << (m.file == exe ? "x " : "l ") << std::hex << ip - m.lo + m.off << (m.file == exe ? "" : " " + m.file);
                for (const Map &c : maps)
                  if (m.file != exe && c.file == exe && from >= c.lo && from < c.hi)
                    s << " " << from - c.lo + c.off;
              }
          e.n[s.str()]++;
        }
        tail += h.size;
      }
      __atomic_store_n(&e.p->data_tail, tail, __ATOMIC_RELEASE);
    }
  }
  for (const Ev &e : ev)
    for (const auto &[a, n] : e.n)
      std::printf("%s %d %s\n", e.name.c_str(), n, a.c_str());
}
