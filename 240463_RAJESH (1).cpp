
#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

template <typename K, typename V> class KeyValueStore {
  std::unordered_map<K, V> store;

public:
  void increment(const K &k) { store[k]++; }
  V get(const K &k) const {
    auto it = store.find(k);
    return it == store.end() ? V{} : it->second;
  }
  const std::unordered_map<K, V> &all() const { return store; }
};

class Query {
public:
  virtual void execute() = 0;
  virtual std::string getType() const = 0;
  virtual ~Query() {}
};

class BufferedFileReader {
  std::ifstream file;
  char *buf;
  size_t bufSize;

public:
  BufferedFileReader(const std::string &path, size_t kbSize) {
    if (kbSize < 256 || kbSize > 1024)
      throw std::invalid_argument("Buffer size must be 256-1024 KB.");
    bufSize = kbSize * 1024;
    buf = new char[bufSize];
    file.open(path, std::ios::binary);
    if (!file.is_open())
      throw std::runtime_error("Cannot open: " + path);
  }
  ~BufferedFileReader() { delete[] buf; }
  bool readChunk(std::string &out) {
    if (!file || file.eof())
      return false;
    file.read(buf, bufSize);
    auto n = file.gcount();
    if (n <= 0)
      return false;
    out.assign(buf, n);
    return true;
  }
  size_t getKB() const { return bufSize / 1024; }
};

class Tokenizer {
public:
  std::vector<std::string> tokenize(const std::string &text) {
    std::vector<std::string> tok;
    size_t i = 0, n = text.size();
    while (i < n) {
      while (i < n && !std::isalnum((unsigned char)text[i]))
        ++i;
      size_t s = i;
      while (i < n && std::isalnum((unsigned char)text[i]))
        ++i;
      if (i > s) {
        std::string w = text.substr(s, i - s);
        for (char &c : w)
          c = (char)std::tolower((unsigned char)c);
        tok.push_back(w);
      }
    }
    return tok;
  }

  std::vector<std::string> tokenize(const std::string &text, size_t minLen) {
    auto all = tokenize(text);
    std::vector<std::string> out;
    for (auto &w : all)
      if (w.size() >= minLen)
        out.push_back(w);
    return out;
  }
};

class VersionedIndex {
  std::unordered_map<std::string, KeyValueStore<std::string, int>> versions;

public:
  void addVersion(const std::string &ver, const std::string &path, size_t kb) {
    if (versions.count(ver))
      throw std::runtime_error("Version exists: " + ver);
    BufferedFileReader reader(path, kb);
    Tokenizer tok;
    KeyValueStore<std::string, int> idx;
    std::string leftover, chunk;
    while (reader.readChunk(chunk)) {
      std::string text = leftover + chunk;
      leftover.clear();
      // save trailing partial word for next chunk
      if (!text.empty() && std::isalnum((unsigned char)text.back())) {
        size_t e = text.size();
        while (e > 0 && std::isalnum((unsigned char)text[e - 1]))
          --e;
        leftover = text.substr(e);
        text.resize(e);
      }
      for (auto &w : tok.tokenize(text))
        idx.increment(w);
    }
    for (auto &w : tok.tokenize(leftover))
      idx.increment(w);
    versions[ver] = idx;
  }
  int wordCount(const std::string &ver, const std::string &word) const {
    auto it = versions.find(ver);
    if (it == versions.end())
      throw std::runtime_error("Version not found: " + ver);
    std::string lo = word;
    for (char &c : lo)
      c = (char)std::tolower((unsigned char)c);
    return it->second.get(lo);
  }
  int diff(const std::string &v1, const std::string &v2,
           const std::string &w) const {
    return wordCount(v1, w) - wordCount(v2, w);
  }
  std::vector<std::pair<std::string, int>> topK(const std::string &ver,
                                                int k) const {
    auto it = versions.find(ver);
    if (it == versions.end())
      throw std::runtime_error("Version not found: " + ver);
    std::vector<std::pair<std::string, int>> v(it->second.all().begin(),
                                               it->second.all().end());
    std::sort(v.begin(), v.end(), [](auto &a, auto &b) {
      return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    if (k > (int)v.size())
      k = v.size();
    return {v.begin(), v.begin() + k};
  }
};

class WordQuery : public Query {
  VersionedIndex &idx;
  std::string ver, word;

public:
  WordQuery(VersionedIndex &i, const std::string &v, const std::string &w)
      : idx(i), ver(v), word(w) {}
  void execute() override {
    std::cout << "Version  : " << ver << "\nWord     : " << word
              << "\nCount    : " << idx.wordCount(ver, word) << "\n";
  }
  std::string getType() const override { return "word"; }
};
class DiffQuery : public Query {
  VersionedIndex &idx;
  std::string v1, v2, word;

public:
  DiffQuery(VersionedIndex &i, const std::string &a, const std::string &b,
            const std::string &w)
      : idx(i), v1(a), v2(b), word(w) {}
  void execute() override {
    std::cout << "Version1 : " << v1 << "\nVersion2 : " << v2
              << "\nWord     : " << word
              << "\nDiff     : " << idx.diff(v1, v2, word) << "  (" << v1
              << " - " << v2 << ")\n";
  }
  std::string getType() const override { return "diff"; }
};
class TopKQuery : public Query {
  VersionedIndex &idx;
  std::string ver;
  int k;

public:
  TopKQuery(VersionedIndex &i, const std::string &v, int n)
      : idx(i), ver(v), k(n) {}
  void execute() override {
    auto res = idx.topK(ver, k);
    std::cout << "Version  : " << ver << "\nTop-" << k << " words:\n";
    int r = 1;
    for (auto &p : res)
      std::cout << "  " << r++ << ". " << p.first << " -> " << p.second << "\n";
  }
  std::string getType() const override { return "top"; }
};

struct Args {
  std::string file, file1, file2, version, version1, version2, queryType, word;
  size_t bufKB = 512;
  int topK = 10;
};
Args parseArgs(int argc, char **argv) {
  Args a;
  for (int i = 1; i + 1 < argc; ++i) {
    std::string k = argv[i], v = argv[i + 1];
    if (k == "--file") {
      a.file = v;
      ++i;
    } else if (k == "--file1") {
      a.file1 = v;
      ++i;
    } else if (k == "--file2") {
      a.file2 = v;
      ++i;
    } else if (k == "--version") {
      a.version = v;
      ++i;
    } else if (k == "--version1") {
      a.version1 = v;
      ++i;
    } else if (k == "--version2") {
      a.version2 = v;
      ++i;
    } else if (k == "--buffer") {
      a.bufKB = std::stoul(v);
      ++i;
    } else if (k == "--query") {
      a.queryType = v;
      ++i;
    } else if (k == "--word") {
      a.word = v;
      ++i;
    } else if (k == "--top") {
      a.topK = std::stoi(v);
      ++i;
    }
  }
  return a;
}

int main(int argc, char **argv) {
  auto t0 = std::chrono::high_resolution_clock::now();
  try {
    if (argc < 2) {
      std::cerr << "Use --help for usage.\n";
      return 1;
    }
    Args a = parseArgs(argc, argv);
    if (a.queryType.empty())
      throw std::invalid_argument("--query required (word|top|diff)");
    if (a.bufKB < 256 || a.bufKB > 1024)
      throw std::invalid_argument("Buffer must be 256-1024 KB.");

    VersionedIndex idx;
    Query *q = nullptr;

    if (a.queryType == "word" || a.queryType == "top") {
      if (a.file.empty() || a.version.empty())
        throw std::invalid_argument("--file and --version required.");
      std::cout << "Indexing '" << a.version << "' ...\n";
      idx.addVersion(a.version, a.file, a.bufKB);
      if (a.queryType == "word") {
        if (a.word.empty())
          throw std::invalid_argument("--word required.");
        q = new WordQuery(idx, a.version, a.word);
      } else {
        q = new TopKQuery(idx, a.version, a.topK);
      }
    } else if (a.queryType == "diff") {
      if (a.file1.empty() || a.file2.empty() || a.version1.empty() ||
          a.version2.empty())
        throw std::invalid_argument("--file1/2 and --version1/2 required.");
      if (a.word.empty())
        throw std::invalid_argument("--word required.");
      std::cout << "Indexing '" << a.version1 << "' ...\n";
      idx.addVersion(a.version1, a.file1, a.bufKB);
      std::cout << "Indexing '" << a.version2 << "' ...\n";
      idx.addVersion(a.version2, a.file2, a.bufKB);
      q = new DiffQuery(idx, a.version1, a.version2, a.word);
    } else {
      throw std::invalid_argument("Unknown query: " + a.queryType);
    }

    std::cout << "\n--- Query Result ---\n";
    q->execute();
    delete q;

  } catch (const std::exception &e) {
    std::cerr << "[ERROR] " << e.what() << "\n";
    return 1;
  }
  auto t1 = std::chrono::high_resolution_clock::now();
  std::chrono::duration<double> dt = t1 - t0;
  Args a2 = parseArgs(argc, argv);
  std::cout << "\nBuffer Size    : " << a2.bufKB << " KB\n";
  std::cout << "Execution Time : " << dt.count() << " seconds\n";
  return 0;
}
