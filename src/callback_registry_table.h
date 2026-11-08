#ifndef _CALLBACK_REGISTRY_TABLE_H_
#define _CALLBACK_REGISTRY_TABLE_H_

#include "callback_registry.h"
#include "debug.h"
#include "settimeout.h"
#include "threadutils.h"
#include <algorithm>
#include <map>
#include <memory>
#include <vector>

class CallbackRegistryTable;
extern CallbackRegistryTable callbackRegistryTable;

// ============================================================================
// Callback registry table
// ============================================================================
//
// This class is used for accessing a registry by ID. The CallbackRegistries
// also have a tree structure. The global loop/registry is the root. However,
// there can also be trees that are independent of the global loop, if a loop
// is created without a parent.
//
// The operations on this class are thread-safe, because they might be used to
// from another thread.
//
class CallbackRegistryTable {

  struct RegistryHandle {
    std::shared_ptr<CallbackRegistry> registry;
    bool r_ref_exists;
  };

  struct FdTimer {
    int loop;
    std::shared_ptr<std::atomic<bool>> active;
  };

public:
  CallbackRegistryTable()
      : mutex(tct_mtx_plain | tct_mtx_recursive), condvar(mutex) {}

  bool exists(int id) {
    Guard guard(&mutex);
    return (registries.find(id) != registries.end());
  }

  // Create a new CallbackRegistry. If parent_id is -1, then there is no parent.
  void create(int id, int parent_id) {
    ASSERT_MAIN_THREAD()
    Guard guard(&mutex);

    if (registries.find(id) != registries.end()) {
      cpp4r::stop("Can't create event loop %d because it already exists.", id);
    }

    // Each new registry is passed our mutex and condvar. These serve as a
    // shared lock across all CallbackRegistries and this
    // CallbackRegistryTable. If each registry had a separate lock, some
    // routines would recursively acquire a lock downward in the
    // CallbackRegistry tree, and some recursively acquire a lock upward;
    // without a shared lock, if these things happen at the same time from
    // different threads, it could deadlock.
    std::shared_ptr<CallbackRegistry> parent;
    if (parent_id != -1) {
      parent = getRegistry(parent_id);
      if (parent == nullptr) {
        cpp4r::stop("Can't create registry. Parent with id %d does not exist.",
                    parent_id);
      }
    }

    auto registry = std::make_shared<CallbackRegistry>(id, &mutex, &condvar);
    registries.emplace(id, RegistryHandle{registry, true});
    try {
      if (parent != nullptr) {
        parent->children.push_back(registry);
        registry->parent = parent;
      }
    } catch (...) {
      registries.erase(id);
      throw;
    }
  }

  // Returns a shared_ptr to the registry. If the registry is not present in
  // the table, or if the target CallbackRegistry has already been deleted,
  // then the shared_ptr is empty.
  std::shared_ptr<CallbackRegistry> getRegistry(int id) {
    Guard guard(&mutex);
    auto it = registries.find(id);
    return it == registries.end() ? nullptr : it->second.registry;
  }

  uint64_t scheduleCallback(void (*func)(void *), void *data,
                            double delayMillis, int loop_id) {
    // This method can be called from any thread
    Guard guard(&mutex);

    std::shared_ptr<CallbackRegistry> registry = getRegistry(loop_id);
    if (registry == nullptr) {
      return 0;
    }
    return doExecSetTimeout(registry, func, data, delayMillis, true);
  }

  uint64_t registerFdTimer(int loop,
                           std::shared_ptr<std::atomic<bool>> active) {
    Guard guard(&mutex);
    uint64_t id = Callback::allocateId();
    fdTimers.emplace(id, FdTimer{loop, active});
    return id;
  }

  void removeFdTimer(uint64_t id) {
    Guard guard(&mutex);
    fdTimers.erase(id);
  }

  bool clearTimer(uint64_t id) {
    Guard guard(&mutex);
    auto fd = fdTimers.find(id);
    if (fd != fdTimers.end())
      return fd->second.active->exchange(false);
    for (const auto &entry : registries) {
      if (entry.second.registry->cancel(id))
        return true;
    }
    return false;
  }

  // This is called when the R loop handle referring to a CallbackRegistry is
  // destroyed. Returns true if the CallbackRegistry exists and this function
  // has not previously been called on it; false otherwise.
  bool notifyRRefDeleted(int id) {
    ASSERT_MAIN_THREAD()
    Guard guard(&mutex);

    auto it = registries.find(id);
    if (it == registries.end() || !it->second.r_ref_exists) {
      return false;
    }

    it->second.r_ref_exists = false;
    pruneRegistries();
    return true;
  }

  // Iterate over all registries, and remove a registry when:
  // * If the loop has a parent:
  //   * There's no R loop object referring to it, AND the registry is empty.
  // * If the loop does not have a parent:
  //   * There's no R loop object referring to it. (Dont' need the registry to
  //     be empty, because if there's no parent and no R reference to the loop,
  //     there is no way to execute callbacks in the registry.)
  void pruneRegistries() {
    ASSERT_MAIN_THREAD()
    Guard guard(&mutex);

    // Iterate over all registries. Remove under the following conditions:
    // * There are no more R loop handle references to the registry, AND
    // * The registry is empty, OR the registry has no parent.
    // This logic is equivalent to the logic describing the function, just in
    // a different order.
    //
    // std::map are sorted, and children always have a larger ID than their
    // parents. Because of this, if there is a case where initially a child does
    // not have any R refs, but the parent does have an R ref, then the parent's
    // R ref is deleted, both will removed in a single pass.
    auto it = registries.begin();
    while (it != registries.end()) {
      if (!it->second.r_ref_exists &&
          (it->second.registry->empty() ||
           it->second.registry->parent == nullptr)) {
        it = removeRegistry(it);
      } else {
        ++it;
      }
    }
  }

  // Remove a callback registry from the table
  bool remove(int id) {
    // Removal is always called from the main thread.
    ASSERT_MAIN_THREAD()
    Guard guard(&mutex);

    auto it = registries.find(id);
    if (it == registries.end()) {
      return false;
    }
    removeRegistry(it);
    return true;
  }

private:
  using RegistryMap = std::map<int, RegistryHandle>;
  RegistryMap::iterator removeRegistry(RegistryMap::iterator it) {
    const auto &registry = it->second.registry;
    for (const auto &fd : fdTimers) {
      if (fd.second.loop == it->first)
        fd.second.active->store(false);
    }
    // Deregister this object from its parent. Do it here instead of the in the
    // CallbackRegistry destructor, for two reasons: One is that we can be 100%
    // sure that the deregistration happens right now (it's possible that the
    // object's destructor won't run yet, because someone else has a shared_ptr
    // to it). Second, we can't reliably use a shared_ptr to the object from
    // inside its destructor; we need to some pointer comparison, but by the
    // time the destructor runs, you can't run shared_from_this() in the object,
    // because there are no more shared_ptrs to it.
    std::shared_ptr<CallbackRegistry> parent = registry->parent;
    if (parent != nullptr) {
      auto &siblings = parent->children;
      auto sibling = std::find(siblings.begin(), siblings.end(), registry);
      if (sibling != siblings.end())
        siblings.erase(sibling);
    }

    // Tell the children that they no longer have a parent.
    for (const auto &child : registry->children) {
      child->parent.reset();
    }

    return registries.erase(it);
  }

  RegistryMap registries;
  std::map<uint64_t, FdTimer> fdTimers;
  Mutex mutex;
  ConditionVariable condvar;
};

#endif
