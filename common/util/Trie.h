#pragma once

#include <string>
#include <vector>
#ifdef __vita__
#include <algorithm>
#include <utility>
#endif

#include "common/util/Assert.h"

/*!
 * A simple prefix tree. It works similarly to a map, but also supports fast lookups by prefix with
 * the ability to lookup all entries with keys that begin with a given prefix.
 *
 * It owns the memory for the objects it stores.
 * Doing an insert will create a copy of your object.
 *
 * Other than deleting the whole thing, there is no support for removing a node.
 */
template <typename T>
class Trie {
 public:
  Trie() = default;
  Trie(const Trie&) = delete;
  Trie& operator=(const Trie&) = delete;

  // Insert an object, replacing an existing one if it exists
  void insert(const std::string& str, const T& obj);

  // Get the object at the string. Default construct a new one if none exists.
  T* operator[](const std::string& str);

  // Lookup an existing object. If none exists, return nullptr.
  T* lookup(const std::string& str) const;

  // return the number of entries.
  int size() const { return m_size; }

  // Get all objects starting with the given prefix.
  std::vector<T*> lookup_prefix(const std::string& str) const;

  // Finds the longest prefix match starting at offset `off` in string `in`.
  const T* find_longest_prefix(const std::string& in, int off) const;

  // Get all nodes in the tree.
  std::vector<T*> get_all_nodes() const;
  ~Trie();

 private:
  static constexpr int CHAR_SIZE = 256;

  static int idx(char c) { return (u8)c; }

  struct Node {
    T* value = nullptr;
#ifdef __vita__
    // On the Vita a node keeps only the children it has, sorted by character: a table of 256 is
    // 1 KB a node there, and the font banks' tries (common/util/font), all built at startup, took
    // about 30 MB of its main memory (docs/vita/ROADMAP.md).
    std::vector<std::pair<unsigned char, Node*>> children;

    Node* child(unsigned char c) const {
      auto it = std::lower_bound(children.begin(), children.end(), c,
                                 [](const auto& e, unsigned char k) { return e.first < k; });
      return it != children.end() && it->first == c ? it->second : nullptr;
    }
    Node* make_child(unsigned char c) {
      auto it = std::lower_bound(children.begin(), children.end(), c,
                                 [](const auto& e, unsigned char k) { return e.first < k; });
      if (it != children.end() && it->first == c) {
        return it->second;
      }
      return children.insert(it, {c, new Node()})->second;
    }
    template <typename F>
    void for_each_child(F&& f) const {
      for (const auto& e : children) {
        f(e.second);
      }
    }
#else
    Node* children[CHAR_SIZE] = {0};

    Node* child(unsigned char c) const { return children[c]; }
    Node* make_child(unsigned char c) {
      if (!children[c]) {
        children[c] = new Node();
      }
      return children[c];
    }
    template <typename F>
    void for_each_child(F&& f) const {
      for (auto child : children) {
        if (child) {
          f(child);
        }
      }
    }
#endif

    void delete_children() {
      if (value) {
        delete value;
        value = nullptr;
      }
      for_each_child([](Node* child) {
        child->delete_children();
        delete child;
      });
    }

    /*!
     * Return true if a new object was inserted.
     */
    bool insert(const char* str, const T* obj) {
      if (!*str) {
        // we are the child!
        if (value) {
          delete value;
          value = new T(*obj);
          return false;  // didn't change the count.
        } else {
          value = new T(*obj);
          return true;  // did change the count
        }

      } else {
        // still more to go
        return make_child(idx(*str))->insert(str + 1, obj);
      }
    }

    T* bracket_operator(const char* str, bool* inserted) {
      if (!*str) {
        // we are the child!
        if (!value) {
          value = new T();
          *inserted = true;
        } else {
          *inserted = false;
        }

        return value;
      } else {
        // still more to go
        return make_child(idx(*str))->bracket_operator(str + 1, inserted);
      }
    }

    T* lookup(const char* str) const {
      if (!*str) {
        return value;
      }
      if (const Node* next = child(idx(*str))) {
        return next->lookup(str + 1);
      }
      return nullptr;
    }

    void get_all_children(std::vector<T*>& result) const {
      if (value) {
        result.push_back(value);
      }
      for_each_child([&](const Node* child) { child->get_all_children(result); });
    }

    std::vector<T*> lookup_prefix(const char* str) const {
      if (!*str) {
        std::vector<T*> result;
        get_all_children(result);
        return result;
      } else {
        if (const Node* next = child(idx(*str))) {
          return next->lookup_prefix(str + 1);
        } else {
          return {};
        }
      }
    }

    const T* find_longest_prefix(const std::string& in, int off) const {
      const Node* node = this;
      const T* best = nullptr;

      for (int j = off; j < (int)in.size(); ++j) {
        unsigned char c = static_cast<unsigned char>(in[j]);
        node = node->child(c);
        if (!node) {
          break;
        }
        if (node->value) {
          best = node->value;
        }
      }
      return best;
    }
  };

  Node m_root;
  int m_size = 0;
};

template <typename T>
Trie<T>::~Trie() {
  m_root.delete_children();
  m_size = 0;
}

template <typename T>
void Trie<T>::insert(const std::string& str, const T& obj) {
  if (m_root.insert(str.c_str(), &obj)) {
    m_size++;
  }
}

template <typename T>
T* Trie<T>::lookup(const std::string& str) const {
  return m_root.lookup(str.c_str());
}

template <typename T>
T* Trie<T>::operator[](const std::string& str) {
  bool added = false;
  auto result = m_root.bracket_operator(str.c_str(), &added);
  if (added) {
    m_size++;
  }
  return result;
}

template <typename T>
std::vector<T*> Trie<T>::lookup_prefix(const std::string& str) const {
  return m_root.lookup_prefix(str.c_str());
}

template <typename T>
const T* Trie<T>::find_longest_prefix(const std::string& in, int off) const {
  return m_root.find_longest_prefix(in, off);
}

template <typename T>
std::vector<T*> Trie<T>::get_all_nodes() const {
  std::vector<T*> result;
  m_root.get_all_children(result);
  return result;
}
