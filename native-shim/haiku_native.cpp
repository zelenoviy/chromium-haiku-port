// Copyright 2026 The Chromium Authors
// Copyright 2021 Gerasim Troeglazov. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file in this directory.
//
// The audio part (BSoundPlayer output, API v5) follows the structure of
// Gerasim Troeglazov's QtWebEngine 5.15 Haiku audio backend
// (media/audio/haiku/*, BSD-style licence), adapted and fixed; see
// docs/CREDITS.md. The exit-hang guard for an open BSoundPlayer is informed by
// Beacon-OS (spacemonkeyboom).

// libchromium_haiku_native.so: the Haiku-native side of Chromium's Haiku port
// (stage 6.2, docs/notes/stage6-2-design.md). Built with Haiku's compiler and
// libstdc++ like libbe itself, so BeAPI subclasses, RTTI and exceptions stay
// on this side. Chromium sees only the C interface in
// ui/haiku_native/haiku_native_api.h and loads this library with dlopen.
// Audio (v5): BSoundPlayer objects live here too; their callback runs on the
// Media Kit real-time thread, not on the looper.
//
// Threads: one BLooper "ChromiumNative" owns every request and every
// BFilePanel; panels send their results to it. Callbacks into Chromium run on
// that looper thread. This library does not create a BApplication unless
// hn_window_api::app_start is called (native Ozone platform "haiku", stage
// 11.1). The Wayland launch never calls app_start: the x512 Wayland server
// creates be_app on the first wl_display_connect and static_casts it to its
// own class. app_start refuses to run when be_app is already set.

#include <AppFileInfo.h>
#include <Application.h>
#include <PrintJob.h>
#include <AppDefs.h>
#include <Archivable.h>
#include <Bitmap.h>
#include <Button.h>
#include <Clipboard.h>
#include <Deskbar.h>
#include <Directory.h>
#include <FindDirectory.h>
#include <Entry.h>
#include <File.h>
#include <FilePanel.h>
#include <Font.h>
#include <Input.h>
#include <Key.h>
#include <KeyStore.h>
#include <Looper.h>
#include <MediaDefs.h>
#include <MediaAddOn.h>
#include <MediaRecorder.h>
#include <MediaRoster.h>
#include <Message.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <MessageFilter.h>
#include <Messenger.h>
#include <MimeType.h>
#include <Mime.h>
#include <NetworkDevice.h>
#include <Node.h>
#include <NodeInfo.h>
#include <Notification.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <Roster.h>
#include <Screen.h>
#include <String.h>
#include <SoundPlayer.h>
#include <TextControl.h>
#include <StorageDefs.h>
#include <Cursor.h>
#include <InterfaceDefs.h>
#include <TypeConstants.h>
#include <View.h>
#include <Window.h>
#include <image.h>
#include <math.h>

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <new>
#include <thread>
#include <map>
#include <string>
#include <algorithm>
#include <vector>

#include "ui/haiku_native/haiku_native_api.h"

// libgame. Same signature as os/game/WindowScreen.h. C++ linkage, so this
// stays in the global namespace; the game-kit header pulls in the accelerant.
void set_mouse_position(int32 x, int32 y);

namespace {

enum : uint32 {
  kMsgShow = 'hnSh',
  kMsgCancel = 'hnCa',
  kMsgStartDataDrag = 'hnDg',
  kMsgCancelDataDrag = 'hnDc',
  kMsgFilterChanged = 'hnFl',
  kMsgDeferredQuit = 'hnDq',
};
const char kIdField[] = "hn:id";

std::atomic<bool> g_shutting_down{false};
const bool g_debug = getenv("HAIKU_NATIVE_DEBUG") != NULL;
#define HN_LOG(...) do { if (g_debug) { fprintf(stderr, "haiku_native: " __VA_ARGS__); fputc('\n', stderr); } } while (0)
std::atomic<uint64_t> g_next_id{1};

std::string Lower(const std::string& s) {
  std::string r(s);
  for (char& c : r) {
    if (c >= 'A' && c <= 'Z')
      c = c - 'A' + 'a';
  }
  return r;
}

// Extension filter supporting multiple selectable groups and an "All Files"
// mode (activeGroup < 0). Directories and links to directories always pass so
// the user can navigate.
// BMenuItem(const char*, BMessage*, shortcut, modifiers): in 2026 Haiku changed
// the shortcut parameter from char to uint32 (multi-byte shortcuts), so a shim
// built with the new headers references
// _ZN9BMenuItemC1EPKcP8BMessagejj, which older libbe (Airos, RenkuOS) does not
// export. New libbe still exports the old char overload
// _ZN9BMenuItemC1EPKcP8BMessagecj as a compatibility wrapper that forwards to
// the uint32 constructor, and old libbe has only that one, so construct
// through the char overload: same object, and this shim never sets a shortcut
// here. Called as a plain function on raw storage (Itanium ABI: the complete
// object constructor takes this as its first argument).
//
extern "C" void hn_BMenuItem_ctor_char(void* self, const char* label,
                                      BMessage* message, char shortcut,
                                      uint32 modifiers)
    __asm__("_ZN9BMenuItemC1EPKcP8BMessagecj");

BMenuItem* NewMenuItemCompat(const char* label, BMessage* message) {
  void* mem = ::operator new(sizeof(BMenuItem));
  hn_BMenuItem_ctor_char(mem, label, message, 0, 0);
  return static_cast<BMenuItem*>(mem);
}

class ExtensionFilter : public BRefFilter {
 public:
  ExtensionFilter(std::vector<std::vector<std::string>> groups,
                  int activeGroup)
      : fGroups(std::move(groups)), fActiveGroup(activeGroup) {}

  void SetActiveGroup(int group) {
    std::lock_guard<std::mutex> lock(fMutex);
    fActiveGroup = group;
  }

  bool Filter(const entry_ref* ref, BNode* node, struct stat_beos* st,
              const char* mimeType) override {
    if (node != NULL && node->IsDirectory())
      return true;
    BEntry entry(ref, true);
    if (entry.IsDirectory())
      return true;
    std::lock_guard<std::mutex> lock(fMutex);
    if (fActiveGroup < 0 ||
        static_cast<size_t>(fActiveGroup) >= fGroups.size()) {
      return true;
    }
    const auto& suffixes = fGroups[static_cast<size_t>(fActiveGroup)];
    if (suffixes.empty())
      return true;
    std::string name = Lower(ref->name);
    for (const std::string& s : suffixes) {
      if (name.size() > s.size()
          && name.compare(name.size() - s.size(), s.size(), s) == 0)
        return true;
    }
    return false;
  }

 private:
  std::mutex fMutex;
  std::vector<std::vector<std::string>> fGroups;  // ".html", lower case
  int fActiveGroup = -1;
};

struct Request {
  uint64_t id = 0;
  int kind = HN_OPEN_FILE;
  std::string title;
  std::string defaultPath;
  std::string acceptLabel;
  std::vector<std::vector<std::string>> extGroups;
  std::vector<std::string> extGroupLabels;
  bool includeAllFiles = false;
  int initialExtGroup = 0;
  int activeExtGroup = -1;
  bool noFilter = true;
  hn_file_done_fn done = NULL;
  void* ctx = NULL;
  bool finished = false;
  BFilePanel* panel = NULL;
  ExtensionFilter* filter = NULL;
  uint32_t parent_widget = 0;
  BWindow* subset_parent = NULL;
};

// Defined after the window registry. Attaches a modal panel to a live native
// parent, or leaves the app-modal feel when the id is unknown (Wayland).
void AttachFilePanelParent(BFilePanel* panel, uint32_t parent_widget,
                           BWindow** subset_parent);
void DetachFilePanelParent(BFilePanel* panel, BWindow* subset_parent);
bool EnsureOpenFilter();

class NativeLooper : public BLooper {
 public:
  NativeLooper() : BLooper("ChromiumNative") {}
  ~NativeLooper() override {
    for (auto& [id, r] : fRequests)
      Destroy(r);
  }

  void MessageReceived(BMessage* msg) override {
    switch (msg->what) {
      case kMsgShow: {
        Request* r = NULL;
        if (msg->FindPointer("request", (void**)&r) == B_OK && r != NULL)
          Show(r);
        return;
      }
      case kMsgCancel: {
        Request* r = Find(msg);
        HN_LOG("cancel request (found %d)", r != NULL);
        if (r != NULL) {
          Finish(r, HN_CANCEL, {});
          Remove(r);
        }
        return;
      }
      case B_REFS_RECEIVED: {
        Request* r = Find(msg);
        if (r == NULL)
          return;
        std::vector<std::string> paths;
        entry_ref ref;
        for (int32 i = 0; msg->FindRef("refs", i, &ref) == B_OK; i++) {
          BPath p(&ref);
          if (p.InitCheck() == B_OK)
            paths.push_back(p.Path());
        }
        // An empty list counts as a cancel (Firefox would wait forever).
        Finish(r, paths.empty() ? HN_CANCEL : HN_OK, paths);
        return;
      }
      case B_SAVE_REQUESTED: {
        Request* r = Find(msg);
        if (r == NULL)
          return;
        entry_ref dir;
        const char* name = NULL;
        BPath p;
        if (msg->FindRef("directory", &dir) == B_OK
            && msg->FindString("name", &name) == B_OK
            && p.SetTo(&dir) == B_OK && p.Append(name) == B_OK) {
          Finish(r, HN_OK, {p.Path()});
        } else {
          Finish(r, HN_ERROR, {});
        }
        return;
      }
      case kMsgFilterChanged: {
        Request* r = Find(msg);
        int32 group = -1;
        if (r != NULL && r->filter != NULL && r->panel != NULL &&
            msg->FindInt32("group", &group) == B_OK) {
          r->activeExtGroup = group;
          r->filter->SetActiveGroup(group);
          r->panel->Refresh();
          if (r->kind == HN_SAVE_FILE && group >= 0 &&
              static_cast<size_t>(group) < r->extGroups.size() &&
              !r->extGroups[static_cast<size_t>(group)].empty() &&
              r->panel->Window()->Lock()) {
            BTextControl* tc = dynamic_cast<BTextControl*>(
                r->panel->Window()->FindView("text view"));
            if (tc != NULL && tc->Text() != NULL) {
              std::string cur = tc->Text();
              std::string curLower = Lower(cur);
              const std::string& newExt =
                  r->extGroups[static_cast<size_t>(group)][0];
              for (const auto& grp : r->extGroups) {
                bool replaced = false;
                for (const std::string& ext : grp) {
                  if (curLower.size() > ext.size() &&
                      curLower.compare(curLower.size() - ext.size(),
                                       ext.size(), ext) == 0) {
                    std::string updated =
                        cur.substr(0, cur.size() - ext.size()) + newExt;
                    tc->SetText(updated.c_str());
                    replaced = true;
                    break;
                  }
                }
                if (replaced)
                  break;
              }
            }
            r->panel->Window()->Unlock();
          }
        }
        return;
      }
      case B_CANCEL: {
        // Sent whenever the panel hides, also after a selection.
        Request* r = Find(msg);
        if (r != NULL) {
          Finish(r, HN_CANCEL, {});
          Remove(r);
        }
        return;
      }
    }
    BLooper::MessageReceived(msg);
  }

 private:
  Request* Find(BMessage* msg) {
    uint64 id = 0;
    if (msg->FindUInt64(kIdField, &id) != B_OK)
      return NULL;
    auto it = fRequests.find(id);
    return it == fRequests.end() ? NULL : it->second;
  }

  void Show(Request* r) {
    fRequests[r->id] = r;
    if (be_app == NULL) {
      Finish(r, HN_ERROR, {});
      Remove(r);
      return;
    }

    entry_ref dirRef;
    bool haveDir = false;
    std::string leaf;
    if (!r->defaultPath.empty()) {
      BEntry e(r->defaultPath.c_str(), true);
      if (e.IsDirectory()) {
        haveDir = e.GetRef(&dirRef) == B_OK;
      } else {
        BPath p(r->defaultPath.c_str());
        BPath parent;
        if (p.InitCheck() == B_OK) {
          leaf = p.Leaf();
          if (p.GetParent(&parent) == B_OK) {
            BEntry pe(parent.Path(), true);
            haveDir = pe.IsDirectory() && pe.GetRef(&dirRef) == B_OK;
          }
        }
      }
    }

    bool save = r->kind == HN_SAVE_FILE;
    uint32 flavors = r->kind == HN_OPEN_FOLDER ? B_DIRECTORY_NODE
                                               : B_FILE_NODE | B_SYMLINK_NODE;
    bool showTypeMenu = false;
    int activeGroup = -1;
    if (r->kind != HN_OPEN_FOLDER && !r->noFilter) {
      size_t groupCount = r->extGroups.size();
      showTypeMenu = (groupCount > 1) || (groupCount == 1 && r->includeAllFiles);
      if (r->initialExtGroup >= 0 &&
          static_cast<size_t>(r->initialExtGroup) < groupCount) {
        activeGroup = r->initialExtGroup;
      } else if (r->includeAllFiles) {
        activeGroup = -1;
      } else if (groupCount > 0) {
        activeGroup = 0;
      }
      r->activeExtGroup = activeGroup;
      r->filter = new ExtensionFilter(r->extGroups, activeGroup);
    }

    BMessage templ(save ? B_SAVE_REQUESTED : B_REFS_RECEIVED);
    templ.AddUInt64(kIdField, r->id);
    BMessenger target(this);

    // BFilePanel's constructor sets RLIMIT_NOFILE to 512 unconditionally
    // (FilePanel.cpp); Chromium's browser raised it to 8192. Put it back.
    struct rlimit saved;
    bool haveLimit = getrlimit(RLIMIT_NOFILE, &saved) == 0;
    r->panel = new BFilePanel(save ? B_SAVE_PANEL : B_OPEN_PANEL, &target,
        haveDir ? &dirRef : NULL, flavors, r->kind == HN_OPEN_MULTI, &templ,
        r->filter, true /* modal: app-modal (6.2a) */, true);
    if (haveLimit) {
      struct rlimit now;
      if (getrlimit(RLIMIT_NOFILE, &now) == 0 && now.rlim_cur != saved.rlim_cur
          && setrlimit(RLIMIT_NOFILE, &saved) != 0) {
        fprintf(stderr, "haiku_native: restoring RLIMIT_NOFILE to %llu: %s\n",
            (unsigned long long)saved.rlim_cur, strerror(errno));
      }
    }

    if (save && !leaf.empty())
      r->panel->SetSaveText(leaf.c_str());
    if (!r->acceptLabel.empty())
      r->panel->SetButtonLabel(B_DEFAULT_BUTTON, r->acceptLabel.c_str());
    if (r->panel->Window()->Lock()) {
      if (!r->title.empty())
        r->panel->Window()->SetTitle(r->title.c_str());
      if (showTypeMenu) {
        BView* cancelBtn = r->panel->Window()->FindView("cancel button");
        BView* backView = cancelBtn ? cancelBtn->Parent() : NULL;
        if (backView != NULL) {
          BPopUpMenu* menu = new BPopUpMenu("file_type_menu");
          for (size_t i = 0; i < r->extGroups.size(); ++i) {
            std::string label =
                i < r->extGroupLabels.size() ? r->extGroupLabels[i] : "";
            if (label.empty()) {
              for (size_t j = 0; j < r->extGroups[i].size(); ++j) {
                if (j > 0) label += ", ";
                label += "*" + r->extGroups[i][j];
              }
            }
            BMessage* m = new BMessage(kMsgFilterChanged);
            m->AddUInt64(kIdField, r->id);
            m->AddInt32("group", static_cast<int32>(i));
            BMenuItem* item = NewMenuItemCompat(label.c_str(), m);
            item->SetTarget(BMessenger(this));
            if (static_cast<int>(i) == activeGroup)
              item->SetMarked(true);
            menu->AddItem(item);
          }
          if (r->includeAllFiles) {
            BMessage* m = new BMessage(kMsgFilterChanged);
            m->AddUInt64(kIdField, r->id);
            m->AddInt32("group", -1);
            BMenuItem* item = NewMenuItemCompat("All Files", m);
            item->SetTarget(BMessenger(this));
            if (activeGroup < 0)
              item->SetMarked(true);
            menu->AddItem(item);
          }
          BRect cFrame = cancelBtn->Frame();
          float spacing = 10.0f;
          if (save) {
            BView* poseView = r->panel->Window()->FindView("PoseView");
            BView* textView = r->panel->Window()->FindView("text view");
            BView* defaultBtn = r->panel->Window()->FindView("default button");
            if (poseView != NULL) {
              float rowHeight = cFrame.Height() + spacing;
              r->panel->Window()->ResizeBy(0.0f, rowHeight);
              poseView->ResizeBy(0.0f, -rowHeight);
              cFrame = cancelBtn->Frame();
              float left = textView ? textView->Frame().left : spacing;
              float right = defaultBtn ? defaultBtn->Frame().right : cFrame.right;
              BRect fieldRect(left, cFrame.top - rowHeight, right,
                              cFrame.top - spacing);
              BMenuField* field = new BMenuField(
                  fieldRect, "file_type_filter", NULL, menu,
                  B_FOLLOW_LEFT_RIGHT | B_FOLLOW_BOTTOM);
              field->SetDivider(0.0f);
              backView->AddChild(field);
            } else {
              delete menu;
            }
          } else {
            float right = cFrame.left - spacing;
            if (right > spacing + 80.0f) {
              BRect fieldRect(spacing, cFrame.top, right, cFrame.bottom);
              BMenuField* field = new BMenuField(
                  fieldRect, "file_type_filter", NULL, menu,
                  B_FOLLOW_LEFT_RIGHT | B_FOLLOW_BOTTOM);
              field->SetDivider(0.0f);
              backView->AddChild(field);
            } else {
              delete menu;
            }
          }
        }
      }
      r->panel->Window()->Unlock();
    }
    // parent_widget 0, or no live native window (Wayland launch): keep the
    // app-modal panel the constructor already made.
    AttachFilePanelParent(r->panel, r->parent_widget, &r->subset_parent);
    r->panel->Show();
  }

  void Finish(Request* r, int status, const std::vector<std::string>& paths) {
    if (r->finished)
      return;
    r->finished = true;
    if (g_shutting_down.load())
      return;
    std::vector<const char*> ptrs;
    for (const std::string& p : paths)
      ptrs.push_back(p.c_str());
    hn_file_result res = {r->id, status, ptrs.empty() ? NULL : ptrs.data(),
        (int)ptrs.size(), r->activeExtGroup};
    r->done(r->ctx, &res);
  }

  void Remove(Request* r) {
    fRequests.erase(r->id);
    Destroy(r);
  }

  static void Destroy(Request* r) {
    HN_LOG("destroy request %llu (panel %p)", (unsigned long long)r->id, r->panel);
    DetachFilePanelParent(r->panel, r->subset_parent);
    r->subset_parent = NULL;
    delete r->panel;  // closes the window
    delete r->filter;
    delete r;
  }

  std::map<uint64_t, Request*> fRequests;
};

pthread_once_t g_once = PTHREAD_ONCE_INIT;
NativeLooper* g_looper = NULL;
BMessenger* g_messenger = NULL;

void CreateLooper() {
  g_looper = new NativeLooper();
  g_looper->Run();
  g_messenger = new BMessenger(g_looper);
}

BMessenger* Messenger() {
  pthread_once(&g_once, CreateLooper);
  return g_messenger;
}

int AppReady() {
  if (be_app == NULL)
    return 0;
  app_info info;
  return be_roster->GetRunningAppInfo(getpid(), &info) == B_OK ? 1 : 0;
}

uint64_t FilePanelShow(const hn_file_request* req, hn_file_done_fn done,
    void* ctx) {
  if (req == NULL || done == NULL || g_shutting_down.load() || !AppReady())
    return 0;
  if (req->struct_size < offsetof(hn_file_request, parent_hint) + sizeof(int))
    return 0;
  Request* r = new Request();
  r->id = g_next_id.fetch_add(1);
  r->kind = req->kind;
  if (req->struct_size >=
      offsetof(hn_file_request, parent_widget) + sizeof(req->parent_widget)) {
    r->parent_widget = req->parent_widget;
  }
  if (req->title)
    r->title = req->title;
  if (req->default_path)
    r->defaultPath = req->default_path;
  if (req->struct_size >=
      offsetof(hn_file_request, accept_label) + sizeof(req->accept_label) &&
      req->accept_label != NULL) {
    r->acceptLabel = req->accept_label;
  }
  const char* const* labels = NULL;
  if (req->struct_size >=
      offsetof(hn_file_request, ext_group_labels) +
          sizeof(req->ext_group_labels)) {
    labels = req->ext_group_labels;
  }
  if (req->struct_size >=
      offsetof(hn_file_request, include_all_files) +
          sizeof(req->include_all_files)) {
    r->includeAllFiles = req->include_all_files != 0;
  }
  if (req->struct_size >=
      offsetof(hn_file_request, initial_ext_group) +
          sizeof(req->initial_ext_group)) {
    r->initialExtGroup = req->initial_ext_group;
  }

  for (int i = 0; req->ext_groups != NULL && i < req->ext_group_count; i++) {
    std::string g = req->ext_groups[i] ? req->ext_groups[i] : "";
    std::vector<std::string> groupSuffixes;
    bool groupWildcard = false;
    size_t start = 0;
    while (start <= g.size()) {
      size_t end = g.find(',', start);
      if (end == std::string::npos)
        end = g.size();
      std::string ext = g.substr(start, end - start);
      if (ext == "*")
        groupWildcard = true;
      else if (!ext.empty())
        groupSuffixes.push_back("." + Lower(ext));
      start = end + 1;
    }
    if (groupWildcard) {
      r->includeAllFiles = true;
    } else if (!groupSuffixes.empty()) {
      r->extGroups.push_back(std::move(groupSuffixes));
      r->extGroupLabels.push_back(
          (labels != NULL && labels[i] != NULL) ? labels[i] : "");
    }
  }
  r->noFilter = r->extGroups.empty();
  r->done = done;
  r->ctx = ctx;
  uint64_t id = r->id;
  BMessage msg(kMsgShow);
  msg.AddPointer("request", r);
  if (Messenger()->SendMessage(&msg) != B_OK) {
    delete r;
    return 0;
  }
  return id;
}

void FilePanelCancel(uint64_t id) {
  if (g_messenger == NULL)
    return;
  BMessage msg(kMsgCancel);
  msg.AddUInt64(kIdField, id);
  g_messenger->SendMessage(&msg);
}

// ---- keystore (API v2, stage 6.2c) ----
// Pattern from HaikuDepot (IdentityAndAccessUtils.cpp): AddKeyring and treat
// B_NAME_IN_USE as success, then GetKey / AddKey. keystore_server checks the
// caller by be_roster->GetRunningAppInfo(team), so this works only in the
// process where x512 created be_app. GetKey and AddKey each ask the user once
// per app ("Allow always" is remembered per signature + path); BKeyStore
// waits for the answer without a timeout.
int KeyStatus(status_t r) {
  switch (r) {
    case B_OK:
      return HN_KEY_OK;
    case B_ENTRY_NOT_FOUND:
      return HN_KEY_NOT_FOUND;
    case B_NOT_ALLOWED:
      return HN_KEY_DENIED;
    default:
      return HN_KEY_UNAVAILABLE;
  }
}

// keystore_server's access window is an ordinary window: it opens while the
// browser starts and the browser window that appears a moment later covers
// it, while cookies and passwords wait for the answer (probe 2026-12-11).
// While a BKeyStore call is blocked, bring keystore_server to the front a few
// times (0.5, 2, 5, 10 and 20 s); a call that needs no window returns within
// milliseconds and never triggers this.
class KeystoreWindowRaiser {
 public:
  KeystoreWindowRaiser() : fThread([this] { Run(); }) {}
  ~KeystoreWindowRaiser() {
    {
      std::lock_guard<std::mutex> lock(fMutex);
      fDone = true;
    }
    fCond.notify_all();
    fThread.join();
  }

 private:
  void Run() {
    using namespace std::chrono;
    const milliseconds kAt[] = {milliseconds(500), seconds(2), seconds(5),
                                seconds(10), seconds(20)};
    const auto start = steady_clock::now();
    std::unique_lock<std::mutex> lock(fMutex);
    for (milliseconds at : kAt) {
      if (fCond.wait_until(lock, start + at, [this] { return fDone; }))
        return;
      app_info info;
      if (be_roster->GetAppInfo("application/x-vnd.Haiku-keystore_server",
                                &info) == B_OK) {
        status_t r = be_roster->ActivateApp(info.team);
        HN_LOG("keystore: raising keystore_server (team %d): %s",
               (int)info.team, strerror(r));
      }
    }
  }

  std::mutex fMutex;
  std::condition_variable fCond;
  bool fDone = false;
  std::thread fThread;
};

int KeystoreGetOrAdd(const char* keyring, const char* identifier,
                     const char* new_secret, char* out, size_t* out_len) {
  if (keyring == NULL || identifier == NULL || out == NULL || out_len == NULL)
    return HN_KEY_UNAVAILABLE;
  if (!AppReady())
    return HN_KEY_NOT_READY;
  BKeyStore store;
  // GetKey and AddKey may each open an access window.
  auto get = [&](BPasswordKey& k) {
    KeystoreWindowRaiser raiser;
    return store.GetKey(keyring, B_KEY_TYPE_PASSWORD, identifier, k);
  };
  status_t r = store.AddKeyring(keyring);
  HN_LOG("keystore: AddKeyring(%s) = %s", keyring, strerror(r));
  if (r != B_OK && r != B_NAME_IN_USE)
    return KeyStatus(r);
  BPasswordKey key;
  r = get(key);
  HN_LOG("keystore: GetKey = %s", strerror(r));
  std::string secret;
  if (r == B_OK) {
    secret = key.Password() ? key.Password() : "";
  } else if (r == B_ENTRY_NOT_FOUND && new_secret != NULL) {
    BPasswordKey fresh(new_secret, B_KEY_PURPOSE_GENERIC, identifier);
    {
      KeystoreWindowRaiser raiser;
      r = store.AddKey(keyring, fresh);
    }
    HN_LOG("keystore: AddKey = %s", strerror(r));
    if (r == B_OK) {
      secret = new_secret;
    } else if (r == B_NAME_IN_USE) {
      // Another browser instance added it in between: use theirs.
      r = get(key);
      if (r == B_OK)
        secret = key.Password() ? key.Password() : "";
    }
  }
  if (r != B_OK)
    return KeyStatus(r);
  if (secret.size() > *out_len)
    return HN_KEY_TOO_LONG;
  memcpy(out, secret.data(), secret.size());
  *out_len = secret.size();
  return HN_KEY_OK;
}

// ---- notifications (stage 6.2b) ----

notification_type NotifyType(int type) {
  switch (type) {
    case HN_NOTIFY_IMPORTANT: return B_IMPORTANT_NOTIFICATION;
    case HN_NOTIFY_ERROR: return B_ERROR_NOTIFICATION;
    case HN_NOTIFY_PROGRESS: return B_PROGRESS_NOTIFICATION;
    default: return B_INFORMATION_NOTIFICATION;
  }
}

// Clicks (version 4). notification_server launches a helper application
// (kClickHelperSignature, notification_click_helper.cpp) with the browser's
// team id and the message id; the helper sends kClickWhat to this team's
// be_app, and the filter below hands it to the registered Chromium callback.
const char kClickHelperSignature[] = "application/x-vnd.Chromium-NotificationClick";
const uint32 kClickWhat = 'HNcl';

std::mutex g_click_mutex;
hn_notify_click_fn g_click_fn = NULL;
void* g_click_ctx = NULL;
std::atomic<bool> g_click_filter_installed{false};

filter_result ClickFilter(BMessage* msg, BHandler**, BMessageFilter*) {
  if (msg->what != kClickWhat)
    return B_DISPATCH_MESSAGE;
  const char* id = NULL;
  if (msg->FindString("id", &id) == B_OK && id != NULL &&
      !g_shutting_down.load()) {
    hn_notify_click_fn fn;
    void* ctx;
    {
      std::lock_guard<std::mutex> lock(g_click_mutex);
      fn = g_click_fn;
      ctx = g_click_ctx;
    }
    HN_LOG("notify: click %s (handler %s)", id, fn != NULL ? "set" : "none");
    if (fn != NULL)
      fn(ctx, id);
  }
  return B_SKIP_MESSAGE;
}

void NotifySetClickHandler(hn_notify_click_fn fn, void* ctx) {
  std::lock_guard<std::mutex> lock(g_click_mutex);
  g_click_fn = fn;
  g_click_ctx = ctx;
}

// Adds the filter to be_app once (x512's Application runs its own looper).
bool EnsureClickFilter() {
  if (g_click_filter_installed.load())
    return true;
  if (be_app == NULL || be_app->LockWithTimeout(1000000) != B_OK)
    return false;
  if (!g_click_filter_installed.load()) {
    be_app->AddCommonFilter(new BMessageFilter(kClickWhat, ClickFilter));
    g_click_filter_installed.store(true);
  }
  be_app->Unlock();
  return true;
}

// 1 when clicks can work: a handler is registered, the helper is known to the
// roster (installed and mimeset), and the filter is in place.
bool ClickRoutingReady() {
  {
    std::lock_guard<std::mutex> lock(g_click_mutex);
    if (g_click_fn == NULL)
      return false;
  }
  entry_ref helper;
  if (be_roster->FindApp(kClickHelperSignature, &helper) != B_OK)
    return false;
  return EnsureClickFilter();
}

int NotifyShow(const hn_notification* n) {
  if (n == NULL ||
      n->struct_size < offsetof(hn_notification, timeout_us) +
                           sizeof(n->timeout_us) ||
      n->message_id == NULL)
    return HN_NOTIFY_FAILED;
  if (!AppReady())
    return HN_NOTIFY_NOT_READY;
  // The constructor takes signature, file name and the vector icon of the
  // running application (registrar), so the server shows Chromium's icon
  // unless SetIcon() below replaces it.
  BNotification note(NotifyType(n->type));
  if (note.InitCheck() != B_OK)
    return HN_NOTIFY_FAILED;
  note.SetMessageID(n->message_id);
  if (n->group != NULL)
    note.SetGroup(n->group);
  note.SetTitle(n->title != NULL ? n->title : "");
  note.SetContent(n->content != NULL ? n->content : "");
  if (n->type == HN_NOTIFY_PROGRESS)
    note.SetProgress(n->progress);
  if (n->icon_bgra != NULL && n->icon_width > 0 && n->icon_height > 0 &&
      n->icon_width <= 512 && n->icon_height <= 512) {
    BBitmap icon(BRect(0, 0, n->icon_width - 1, n->icon_height - 1), 0,
                 B_RGBA32);
    if (icon.InitCheck() == B_OK) {
      const size_t row = (size_t)n->icon_width * 4;
      uint8* dst = (uint8*)icon.Bits();
      for (int y = 0; y < n->icon_height; y++)
        memcpy(dst + (size_t)y * icon.BytesPerRow(), n->icon_bgra + y * row,
               row);
      note.SetIcon(&icon);  // copies
    }
  }
  const bool clicks = ClickRoutingReady();
  if (clicks) {
    char team[32];
    snprintf(team, sizeof(team), "%d", (int)getpid());
    note.SetOnClickApp(kClickHelperSignature);
    note.AddOnClickArg(team);
    note.AddOnClickArg(n->message_id);
    const char* click_url = NULL;
    if (n->struct_size >= offsetof(hn_notification, click_url) +
                              sizeof(n->click_url))
      click_url = n->click_url;
    note.AddOnClickArg(click_url != NULL ? click_url : "");
  }
  status_t r = note.Send(n->timeout_us > 0 ? n->timeout_us : -1);
  HN_LOG("notify: show %s (type %d, clicks %d) = %s", n->message_id, n->type,
         clicks ? 1 : 0, strerror(r));
  return r == B_OK ? HN_NOTIFY_OK : HN_NOTIFY_FAILED;
}

int NotifyClose(const char* group, const char* message_id) {
  if (message_id == NULL)
    return HN_NOTIFY_FAILED;
  if (!AppReady())
    return HN_NOTIFY_NOT_READY;
  BNotification note(B_INFORMATION_NOTIFICATION);
  if (note.InitCheck() != B_OK)
    return HN_NOTIFY_FAILED;
  // notification_server replaces by id only within the same group.
  if (group != NULL)
    note.SetGroup(group);
  note.SetMessageID(message_id);
  status_t r = note.Send(1);
  HN_LOG("notify: close %s = %s", message_id, strerror(r));
  return r == B_OK ? HN_NOTIFY_OK : HN_NOTIFY_FAILED;
}


// ---- Audio output (API v5, stage 6.3) ----
// Based on Gerasim Troeglazov's QtWebEngine 5.15 AudioOutputStreamHaiku
// (BSD-style license), rewritten to fix: latency always 0, Stop() clearing the
// callback before the player stopped, no InitCheck/media_server check, and the
// assumption that the mixer's buffer size equals Chromium's (the Chromium side
// now copes with any size). docs/notes/stage6-3-audio-design.md.

}  // namespace

struct hn_audio_input_stream {
  BMediaRecorder* recorder = nullptr;
  media_node input_node = media_node::null;
  bool release_input_node = false;
  hn_audio_input_fn cb = nullptr;
  void* ctx = nullptr;
  int channels = 2;
  std::atomic<bool> running{false};
  std::mutex cb_mutex;
  std::vector<float> scratch;
};

struct hn_audio_stream {
  BSoundPlayer* player = nullptr;
  hn_audio_fill_fn fill = nullptr;
  void* ctx = nullptr;
  int channels = 2;
  int sample_rate = 48000;
  int buffer_frames = 0;
  std::atomic<bool> running{false};
  std::atomic<float> volume{1.0f};
  std::atomic<int64_t> latency_us{0};
  std::atomic<uint64_t> fills{0};
  // Glitch tracking uses only the Media Kit real-time thread plus
  // audio_take_glitch, which Chromium calls from |fill| on that same thread.
  bigtime_t last_perf_us = 0;
  bigtime_t last_real_us = 0;
  int64_t pending_glitch_us = 0;
  uint32_t pending_glitch_count = 0;
};

namespace {

std::mutex g_audio_mutex;
std::vector<hn_audio_stream*> g_audio_streams;  // open players, for exit

void NoteAudioFormat(hn_audio_stream* s, const media_raw_audio_format& format) {
  if (format.channel_count > 0)
    s->channels = (int)format.channel_count;
  if (format.frame_rate > 1000)
    s->sample_rate = (int)(format.frame_rate + 0.5f);
  size_t bps = (format.format & 0xf) ? (format.format & 0xf) : sizeof(float);
  if (format.buffer_size > 0 && s->channels > 0)
    s->buffer_frames = (int)(format.buffer_size / (bps * (size_t)s->channels));
}

void ResetAudioGlitchClock(hn_audio_stream* s) {
  s->last_perf_us = 0;
  s->last_real_us = 0;
  s->pending_glitch_us = 0;
  s->pending_glitch_count = 0;
}

// SoundPlayNode treats lateness above BufferDuration()/3 as "much too late".
// Compare both BTimeSource performance time and system_time() against the
// buffer period so a late or skipped callback is counted even if one clock
// jumps.
void ObserveAudioGlitch(hn_audio_stream* s, int frames,
                        const media_raw_audio_format& format) {
  int rate = s->sample_rate;
  if (format.frame_rate > 1000)
    rate = (int)(format.frame_rate + 0.5f);
  if (rate <= 0)
    rate = 48000;
  if (frames <= 0)
    frames = s->buffer_frames;
  if (frames <= 0)
    return;
  const bigtime_t duration_us = ((bigtime_t)frames * 1000000LL) / rate;
  const bigtime_t real = system_time();
  bigtime_t perf = 0;
  if (s->player)
    perf = s->player->PerformanceTime();
  if (s->last_real_us != 0 && duration_us > 0) {
    bigtime_t real_delta = real - s->last_real_us;
    bigtime_t perf_delta = real_delta;
    if (perf > 0 && s->last_perf_us > 0 && perf >= s->last_perf_us)
      perf_delta = perf - s->last_perf_us;
    bigtime_t delta = real_delta > perf_delta ? real_delta : perf_delta;
    // Slack: one third of the period, matching SoundPlayNode, and never
    // below 1 ms so a 2.6 ms buffer is not flagged by ordinary jitter.
    bigtime_t slack = duration_us / 3;
    if (slack < 1000)
      slack = 1000;
    if (delta > duration_us + slack) {
      int64_t excess = (int64_t)(delta - duration_us);
      s->pending_glitch_us += excess;
      uint32_t n = 1;
      if (duration_us > 0 && excess >= duration_us)
        n = (uint32_t)(excess / duration_us);
      if (n < 1)
        n = 1;
      s->pending_glitch_count += n;
    }
  }
  s->last_real_us = real;
  if (perf > 0)
    s->last_perf_us = perf;
}

void AudioPlayBuffer(void* cookie, void* buffer, size_t size,
                     const media_raw_audio_format& format) {
  // Runs under BSoundPlayer's fLocker (BSoundPlayer::PlayBuffer), on the
  // SoundPlayNode's real-time thread.
  hn_audio_stream* s = static_cast<hn_audio_stream*>(cookie);
  float* out = static_cast<float*>(buffer);
  const int ch = format.channel_count > 0 ? (int)format.channel_count : s->channels;
  const int frames = (int)(size / (sizeof(float) * ch));
  s->fills.fetch_add(1, std::memory_order_relaxed);
  int got = 0;
  if (s->running.load(std::memory_order_acquire) && s->fill &&
      !g_shutting_down.load(std::memory_order_relaxed)) {
    ObserveAudioGlitch(s, frames, format);
    got = s->fill(s->ctx, out, frames, s->latency_us.load(std::memory_order_relaxed));
    if (got < 0) got = 0;
    if (got > frames) got = frames;
  }
  const float v = s->volume.load(std::memory_order_relaxed);
  if (v != 1.0f) {
    for (int i = 0; i < got * ch; i++) out[i] *= v;
  }
  if (got < frames)
    memset(out + (size_t)got * ch, 0, (size_t)(frames - got) * ch * sizeof(float));
}

int AudioQuery(hn_audio_format* out) {
  if (!out) return HN_AUDIO_FAILED;
  if (!BMediaRoster::IsRunning()) return HN_AUDIO_NO_SERVER;
  status_t err = B_OK;
  BMediaRoster* roster = BMediaRoster::Roster(&err);
  if (!roster || err != B_OK) return HN_AUDIO_NO_SERVER;
  media_node mixer;
  if (roster->GetAudioMixer(&mixer) != B_OK) return HN_AUDIO_NO_SERVER;
  out->sample_rate = 48000;
  out->channels = 2;
  out->buffer_frames = 0;
  media_output output;
  int32 count = 0;
  if (roster->GetConnectedOutputsFor(mixer, &output, 1, &count) == B_OK &&
      count > 0) {
    const media_raw_audio_format& f = output.format.u.raw_audio;
    if (f.frame_rate > 1000) out->sample_rate = (int)(f.frame_rate + 0.5f);
    if (f.channel_count > 0) out->channels = (int)f.channel_count;
    size_t bps = (f.format & 0xf) ? (f.format & 0xf) : 4;
    if (f.buffer_size > 0 && f.channel_count > 0)
      out->buffer_frames = (int)(f.buffer_size / (bps * f.channel_count));
  }
  roster->ReleaseNode(mixer);
  HN_LOG("audio: mixer %d Hz, %d ch, %d frames", out->sample_rate, out->channels, out->buffer_frames);
  return HN_AUDIO_OK;
}

hn_audio_stream* AudioOpen(const hn_audio_format* fmt, const char* name,
                           hn_audio_fill_fn fill, void* ctx, int* status) {
  int dummy;
  if (!status) status = &dummy;
  if (!fmt || !fill || fmt->channels <= 0 || fmt->sample_rate <= 0) {
    *status = HN_AUDIO_FAILED;
    return NULL;
  }
  if (!BMediaRoster::IsRunning()) {
    *status = HN_AUDIO_NO_SERVER;
    return NULL;
  }
  media_raw_audio_format f = media_raw_audio_format::wildcard;
  f.frame_rate = (float)fmt->sample_rate;
  f.channel_count = (uint32)fmt->channels;
  f.format = media_raw_audio_format::B_AUDIO_FLOAT;
  f.byte_order = B_MEDIA_HOST_ENDIAN;
  if (fmt->buffer_frames > 0)
    f.buffer_size = (size_t)fmt->buffer_frames * fmt->channels * sizeof(float);
  hn_audio_stream* s = new hn_audio_stream;
  s->fill = fill;
  s->ctx = ctx;
  s->channels = fmt->channels;
  s->player = new BSoundPlayer(&f, name && *name ? name : "Chromium", &AudioPlayBuffer,
                               NULL, s);
  status_t init = s->player->InitCheck();
  if (init != B_OK) {
    HN_LOG("audio: BSoundPlayer InitCheck %s", strerror(init));
    delete s->player;
    delete s;
    *status = BMediaRoster::IsRunning() ? HN_AUDIO_FAILED : HN_AUDIO_NO_SERVER;
    return NULL;
  }
  s->latency_us.store(s->player->Latency());
  {
    std::lock_guard<std::mutex> l(g_audio_mutex);
    g_audio_streams.push_back(s);
  }
  media_raw_audio_format got = s->player->Format();
  NoteAudioFormat(s, got);
  ResetAudioGlitchClock(s);
  HN_LOG("audio: open %s %.0f Hz %u ch buffer %zu bytes latency %lld us", name,
         got.frame_rate, (unsigned)got.channel_count, got.buffer_size,
         (long long)s->latency_us.load());
  *status = HN_AUDIO_OK;
  return s;
}

int AudioStart(hn_audio_stream* s) {
  if (!s) return HN_AUDIO_FAILED;
  ResetAudioGlitchClock(s);
  s->running.store(true, std::memory_order_release);
  status_t r = s->player->Start();
  s->player->SetHasData(true);
  return r == B_OK ? HN_AUDIO_OK : HN_AUDIO_FAILED;
}

void AudioStop(hn_audio_stream* s) {
  if (!s) return;
  // Order matters (Gerasim's bug 2): first make every later PlayBuffer a
  // no-op, then wait for the one that may be inside |fill| right now.
  // SetBufferPlayer takes BSoundPlayer's fLocker, which PlayBuffer holds for
  // the whole callback, so it doubles as a barrier.
  s->running.store(false, std::memory_order_release);
  s->player->SetBufferPlayer(&AudioPlayBuffer);
  s->player->SetHasData(false);
  s->player->Stop(false, true);
}

void AudioSetVolume(hn_audio_stream* s, float v) {
  if (!s) return;
  if (v < 0) v = 0;
  if (v > 1) v = 1;
  s->volume.store(v);
}

void AudioDelete(hn_audio_stream* s) {
  s->running.store(false, std::memory_order_release);
  s->player->SetBufferPlayer(&AudioPlayBuffer);
  delete s->player;  // stops the node, disconnects from the mixer
  delete s;
}

void AudioClose(hn_audio_stream* s) {
  if (!s) return;
  {
    std::lock_guard<std::mutex> l(g_audio_mutex);
    for (size_t i = 0; i < g_audio_streams.size(); i++) {
      if (g_audio_streams[i] == s) {
        g_audio_streams.erase(g_audio_streams.begin() + i);
        break;
      }
    }
  }
  AudioDelete(s);
}

int64_t AudioRefreshLatency(hn_audio_stream* s) {
  if (!s) return 0;
  int64_t l = s->player->Latency();
  s->latency_us.store(l);
  return l;
}

void AudioTakeGlitch(hn_audio_stream* s, int64_t* duration_us, uint32_t* count) {
  int64_t d = 0;
  uint32_t n = 0;
  if (s) {
    d = s->pending_glitch_us;
    n = s->pending_glitch_count;
    s->pending_glitch_us = 0;
    s->pending_glitch_count = 0;
  }
  if (duration_us)
    *duration_us = d;
  if (count)
    *count = n;
}

uint64_t AudioFillCount(hn_audio_stream* s) {
  return s ? s->fills.load(std::memory_order_relaxed) : 0;
}

int64_t AudioServerId() {
  team_id t = be_roster->TeamFor(B_MEDIA_SERVER_SIGNATURE);
  return t >= 0 ? (int64_t)t : -1;
}

// ---- Audio v9: devices, watcher, BMediaRecorder input, screen capture ----

std::vector<hn_audio_input_stream*> g_audio_input_streams;

bool IsDefaultDeviceId(const char* device_id) {
  return !device_id || !*device_id || strcmp(device_id, "default") == 0;
}

bool ParseNodeDeviceId(const char* device_id, media_node_id* out_id) {
  if (!device_id || strncmp(device_id, "node:", 5) != 0) return false;
  char* end = nullptr;
  long v = strtol(device_id + 5, &end, 10);
  if (!end || *end != '\0' || v <= 0) return false;
  *out_id = static_cast<media_node_id>(v);
  return true;
}

bool FindLiveNodeById(BMediaRoster* roster, media_node_id id, media_node* out) {
  live_node_info live[32];
  int32 count = 32;
  if (roster->GetLiveNodes(live, &count) != B_OK) return false;
  for (int32 i = 0; i < count; i++) {
    if (live[i].node.node == id) {
      *out = live[i].node;
      return true;
    }
  }
  return false;
}

int AudioListDevices(int is_input, hn_audio_device* out, int max_devices) {
  if (!out || max_devices <= 0) return 0;
  if (!BMediaRoster::IsRunning()) return -1;
  status_t err = B_OK;
  BMediaRoster* roster = BMediaRoster::Roster(&err);
  if (!roster || err != B_OK) return -1;

  int written = 0;
  live_node_info live[32];
  int32 count = 32;
  if (is_input) {
    // Check default audio input first.
    media_node def_in;
    media_node_id def_id = -1;
    if (roster->GetAudioInput(&def_in) == B_OK) {
      def_id = def_in.node;
      // Only advertise if it actually has a raw audio output (live or free).
      roster->ReleaseNode(def_in);
    }
    if (roster->GetLiveNodes(live, &count, nullptr, nullptr, nullptr,
                             B_PHYSICAL_INPUT | B_BUFFER_PRODUCER) == B_OK) {
      for (int32 i = 0; i < count && written < max_devices; i++) {
        if ((live[i].node.kind & B_BUFFER_PRODUCER) == 0) continue;
        media_output mo;
        int32 mc = 0;
        if (roster->GetFreeOutputsFor(live[i].node, &mo, 1, &mc,
                                      B_MEDIA_RAW_AUDIO) != B_OK ||
            mc <= 0) {
          continue;
        }
        snprintf(out[written].id, sizeof(out[written].id), "node:%ld",
                 (long)live[i].node.node);
        snprintf(out[written].name, sizeof(out[written].name), "%s",
                 live[i].name[0] ? live[i].name : "Haiku Audio Input");
        written++;
      }
    }
    if (written == 0 && def_id > 0) {
      // Default input exists even if not matched by B_PHYSICAL_INPUT filter.
      snprintf(out[written].id, sizeof(out[written].id), "node:%ld", (long)def_id);
      snprintf(out[written].name, sizeof(out[written].name), "Haiku Audio Input");
      written++;
    }
  } else {
    // Output devices: enumerate physical audio outputs (live).
    if (roster->GetLiveNodes(live, &count, nullptr, nullptr, nullptr,
                             B_PHYSICAL_OUTPUT | B_BUFFER_CONSUMER) == B_OK) {
      for (int32 i = 0; i < count && written < max_devices; i++) {
        if ((live[i].node.kind & B_BUFFER_CONSUMER) == 0) continue;
        snprintf(out[written].id, sizeof(out[written].id), "node:%ld",
                 (long)live[i].node.node);
        snprintf(out[written].name, sizeof(out[written].name), "%s",
                 live[i].name[0] ? live[i].name : "Haiku Audio Output");
        written++;
      }
    }
  }
  return written;
}

hn_audio_stream* AudioOpenDevice(const char* device_id,
                                 const hn_audio_format* fmt,
                                 const char* name,
                                 hn_audio_fill_fn fill, void* ctx,
                                 int* status) {
  if (IsDefaultDeviceId(device_id)) {
    return AudioOpen(fmt, name, fill, ctx, status);
  }
  int dummy;
  if (!status) status = &dummy;
  if (!fmt || !fill || fmt->channels <= 0 || fmt->sample_rate <= 0) {
    *status = HN_AUDIO_FAILED;
    return NULL;
  }
  if (!BMediaRoster::IsRunning()) {
    *status = HN_AUDIO_NO_SERVER;
    return NULL;
  }
  status_t err = B_OK;
  BMediaRoster* roster = BMediaRoster::Roster(&err);
  media_node_id target_id = -1;
  media_node target_node = media_node::null;
  if (roster && err == B_OK && ParseNodeDeviceId(device_id, &target_id) &&
      FindLiveNodeById(roster, target_id, &target_node) &&
      (target_node.kind & B_BUFFER_CONSUMER) != 0) {
    // Check if this physical output has a free input (not already owned by the
    // system Audio Mixer). In Haiku, the primary physical output is normally
    // connected to Audio Mixer, so we only bind directly if it has a free input;
    // otherwise we route cleanly through the default mixer via AudioOpen().
    media_input free_in;
    int32 ic = 0;
    if (roster->GetFreeInputsFor(target_node, &free_in, 1, &ic,
                                 B_MEDIA_RAW_AUDIO) == B_OK &&
        ic > 0) {
      media_multi_audio_format f = media_multi_audio_format::wildcard;
      f.frame_rate = (float)fmt->sample_rate;
      f.channel_count = (uint32)fmt->channels;
      f.format = media_raw_audio_format::B_AUDIO_FLOAT;
      f.byte_order = B_MEDIA_HOST_ENDIAN;
      if (fmt->buffer_frames > 0)
        f.buffer_size = (size_t)fmt->buffer_frames * fmt->channels * sizeof(float);
      hn_audio_stream* s = new hn_audio_stream;
      s->fill = fill;
      s->ctx = ctx;
      s->channels = fmt->channels;
      s->player = new BSoundPlayer(target_node, &f,
                                   name && *name ? name : "Chromium",
                                   &free_in, &AudioPlayBuffer, NULL, s);
      if (s->player->InitCheck() == B_OK) {
        s->latency_us.store(s->player->Latency());
        NoteAudioFormat(s, s->player->Format());
        ResetAudioGlitchClock(s);
        {
          std::lock_guard<std::mutex> l(g_audio_mutex);
          g_audio_streams.push_back(s);
        }
        *status = HN_AUDIO_OK;
        return s;
      }
      delete s->player;
      delete s;
    }
  }
  return AudioOpen(fmt, name, fill, ctx, status);
}

bool ResolveInputNode(BMediaRoster* roster, const char* device_id,
                      media_node* out_node, bool* out_release) {
  *out_release = false;
  media_node_id nid = -1;
  if (!IsDefaultDeviceId(device_id) && ParseNodeDeviceId(device_id, &nid)) {
    if (FindLiveNodeById(roster, nid, out_node) &&
        (out_node->kind & B_BUFFER_PRODUCER) != 0) {
      return true;
    }
  }
  if (roster->GetAudioInput(out_node) == B_OK) {
    *out_release = true;
    return true;
  }
  return false;
}

int AudioQueryInput(const char* device_id, hn_audio_format* out) {
  if (!out) return HN_AUDIO_FAILED;
  if (!BMediaRoster::IsRunning()) return HN_AUDIO_NO_SERVER;
  status_t err = B_OK;
  BMediaRoster* roster = BMediaRoster::Roster(&err);
  if (!roster || err != B_OK) return HN_AUDIO_NO_SERVER;

  media_node in_node = media_node::null;
  bool should_release = false;
  if (!ResolveInputNode(roster, device_id, &in_node, &should_release)) {
    return HN_AUDIO_FAILED;
  }
  out->sample_rate = 48000;
  out->channels = 2;
  out->buffer_frames = 1024;
  media_output mo;
  int32 count = 0;
  if ((in_node.kind & B_BUFFER_PRODUCER) != 0 &&
      roster->GetFreeOutputsFor(in_node, &mo, 1, &count, B_MEDIA_RAW_AUDIO) == B_OK &&
      count > 0) {
    const media_raw_audio_format& f = mo.format.u.raw_audio;
    if (f.frame_rate > 1000) out->sample_rate = (int)(f.frame_rate + 0.5f);
    if (f.channel_count > 0) out->channels = (int)f.channel_count;
    size_t bps = (f.format & 0xf) ? (f.format & 0xf) : 2;
    if (f.buffer_size > 0 && f.channel_count > 0)
      out->buffer_frames = (int)(f.buffer_size / (bps * f.channel_count));
  }
  if (should_release) roster->ReleaseNode(in_node);
  return HN_AUDIO_OK;
}

void AudioRecordBuffer(void* cookie, bigtime_t timestamp, void* data,
                       size_t size, const media_format& format) {
  hn_audio_input_stream* s = static_cast<hn_audio_input_stream*>(cookie);
  if (!s || !data || size == 0) return;
  if (!s->running.load(std::memory_order_acquire) ||
      g_shutting_down.load(std::memory_order_relaxed)) {
    return;
  }
  std::lock_guard<std::mutex> lock(s->cb_mutex);
  if (!s->running.load(std::memory_order_acquire) || !s->cb) return;

  const media_raw_audio_format& rf = format.u.raw_audio;
  const int ch = rf.channel_count > 0 ? (int)rf.channel_count : s->channels;
  if (ch <= 0) return;

  if (rf.format == media_raw_audio_format::B_AUDIO_FLOAT) {
    const int frames = (int)(size / (sizeof(float) * ch));
    if (frames > 0) {
      s->cb(s->ctx, static_cast<const float*>(data), frames, ch,
            static_cast<int64_t>(timestamp));
    }
    return;
  }

  size_t bps = rf.format & 0xf;
  if (bps == 0) return;
  const int frames = (int)(size / (bps * ch));
  if (frames <= 0) return;
  const size_t total_samples = (size_t)frames * (size_t)ch;
  if (s->scratch.size() < total_samples) {
    // Only grows once if driver sends a larger buffer than expected.
    s->scratch.resize(total_samples);
  }
  float* dst = s->scratch.data();
  if (rf.format == media_raw_audio_format::B_AUDIO_SHORT) {
    const int16_t* src = static_cast<const int16_t*>(data);
    for (size_t i = 0; i < total_samples; i++) dst[i] = src[i] / 32768.0f;
  } else if (rf.format == media_raw_audio_format::B_AUDIO_INT) {
    const int32_t* src = static_cast<const int32_t*>(data);
    for (size_t i = 0; i < total_samples; i++) dst[i] = (float)(src[i] / 2147483648.0);
  } else if (rf.format == media_raw_audio_format::B_AUDIO_UCHAR) {
    const uint8_t* src = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < total_samples; i++) dst[i] = ((int)src[i] - 128) / 128.0f;
  } else if (rf.format == media_raw_audio_format::B_AUDIO_CHAR) {
    const int8_t* src = static_cast<const int8_t*>(data);
    for (size_t i = 0; i < total_samples; i++) dst[i] = src[i] / 128.0f;
  } else {
    return;
  }
  s->cb(s->ctx, dst, frames, ch, static_cast<int64_t>(timestamp));
}

hn_audio_input_stream* AudioInputOpen(const char* device_id,
                                      const hn_audio_format* fmt,
                                      const char* name,
                                      hn_audio_input_fn cb, void* ctx,
                                      int* status) {
  int dummy;
  if (!status) status = &dummy;
  if (!fmt || !cb || fmt->channels <= 0 || fmt->sample_rate <= 0) {
    *status = HN_AUDIO_FAILED;
    return NULL;
  }
  if (!BMediaRoster::IsRunning()) {
    *status = HN_AUDIO_NO_SERVER;
    return NULL;
  }
  status_t err = B_OK;
  BMediaRoster* roster = BMediaRoster::Roster(&err);
  if (!roster || err != B_OK) {
    *status = HN_AUDIO_NO_SERVER;
    return NULL;
  }

  media_node in_node = media_node::null;
  bool should_release = false;
  if (!ResolveInputNode(roster, device_id, &in_node, &should_release)) {
    *status = HN_AUDIO_FAILED;
    return NULL;
  }

  media_output mo;
  int32 count = 0;
  if ((in_node.kind & B_BUFFER_PRODUCER) == 0 ||
      roster->GetFreeOutputsFor(in_node, &mo, 1, &count, B_MEDIA_RAW_AUDIO) != B_OK ||
      count <= 0) {
    if (should_release) roster->ReleaseNode(in_node);
    *status = HN_AUDIO_FAILED;
    return NULL;
  }

  hn_audio_input_stream* s = new hn_audio_input_stream;
  s->input_node = in_node;
  s->release_input_node = should_release;
  s->cb = cb;
  s->ctx = ctx;
  s->channels = fmt->channels;
  s->scratch.resize((size_t)(fmt->buffer_frames > 0 ? fmt->buffer_frames : 2048) *
                    (size_t)fmt->channels);

  s->recorder = new BMediaRecorder(name && *name ? name : "Chromium Input",
                                   B_MEDIA_RAW_AUDIO);
  if (s->recorder->InitCheck() != B_OK) {
    HN_LOG("audio_in: BMediaRecorder InitCheck %s", strerror(s->recorder->InitCheck()));
    delete s->recorder;
    if (s->release_input_node) roster->ReleaseNode(s->input_node);
    delete s;
    *status = HN_AUDIO_FAILED;
    return NULL;
  }

  // Note: Never use BMediaRecorder::Connect(const media_format&) in vanilla
  // Haiku — MediaRecorder.cpp connects B_MEDIA_RAW_AUDIO to GetAudioMixer()
  // instead of GetAudioInput()! Always pass |in_node| and |mo| explicitly.
  media_format req{};
  req.type = B_MEDIA_RAW_AUDIO;
  req.u.raw_audio = media_raw_audio_format::wildcard;
  req.u.raw_audio.frame_rate = (float)fmt->sample_rate;
  req.u.raw_audio.channel_count = (uint32)fmt->channels;
  req.u.raw_audio.format = media_raw_audio_format::B_AUDIO_FLOAT;
  req.u.raw_audio.byte_order = B_MEDIA_HOST_ENDIAN;

  s->recorder->SetAcceptedFormat(req);
  s->recorder->SetHooks(&AudioRecordBuffer, NULL, s);

  status_t cerr = s->recorder->Connect(in_node, &mo, &req);
  if (cerr != B_OK) {
    // Fallback: accept the driver's native raw audio format and convert in
    // AudioRecordBuffer.
    media_format native_fmt = mo.format;
    s->recorder->SetAcceptedFormat(native_fmt);
    cerr = s->recorder->Connect(in_node, &mo, &native_fmt);
  }
  if (cerr != B_OK) {
    HN_LOG("audio_in: BMediaRecorder Connect failed: %s", strerror(cerr));
    delete s->recorder;
    if (s->release_input_node) roster->ReleaseNode(s->input_node);
    delete s;
    *status = HN_AUDIO_FAILED;
    return NULL;
  }

  {
    std::lock_guard<std::mutex> l(g_audio_mutex);
    g_audio_input_streams.push_back(s);
  }
  *status = HN_AUDIO_OK;
  return s;
}

int AudioInputStart(hn_audio_input_stream* s) {
  if (!s || !s->recorder) return HN_AUDIO_FAILED;
  s->running.store(true, std::memory_order_release);
  status_t err = s->recorder->Start();
  if (err != B_OK && err != EALREADY) {
    s->running.store(false, std::memory_order_release);
    return HN_AUDIO_FAILED;
  }
  return HN_AUDIO_OK;
}

void AudioInputStop(hn_audio_input_stream* s) {
  if (!s || !s->recorder) return;
  s->running.store(false, std::memory_order_release);
  {
    // Wait for any in-flight AudioRecordBuffer callback to exit.
    std::lock_guard<std::mutex> lock(s->cb_mutex);
  }
  s->recorder->Stop();
}

void AudioInputDelete(hn_audio_input_stream* s) {
  s->running.store(false, std::memory_order_release);
  {
    std::lock_guard<std::mutex> lock(s->cb_mutex);
    s->cb = nullptr;
  }
  if (s->recorder) {
    s->recorder->Stop();
    s->recorder->Disconnect();
    delete s->recorder;
    s->recorder = nullptr;
  }
  if (s->release_input_node && BMediaRoster::IsRunning()) {
    BMediaRoster* roster = BMediaRoster::CurrentRoster();
    if (roster) roster->ReleaseNode(s->input_node);
  }
  delete s;
}

void AudioInputClose(hn_audio_input_stream* s) {
  if (!s) return;
  {
    std::lock_guard<std::mutex> l(g_audio_mutex);
    for (size_t i = 0; i < g_audio_input_streams.size(); i++) {
      if (g_audio_input_streams[i] == s) {
        g_audio_input_streams.erase(g_audio_input_streams.begin() + i);
        break;
      }
    }
  }
  AudioInputDelete(s);
}

// Lightweight BLooper watching Media Kit device/server notifications.
// Works even without BApplication.
class HnMediaWatcherLooper : public BLooper {
 public:
  HnMediaWatcherLooper() : BLooper("ChromiumMediaWatch") {}
  void MessageReceived(BMessage* msg) override {
    if (!msg) return;
    int reason = 0;
    switch (msg->what) {
      case B_MEDIA_DEFAULT_CHANGED:
        reason = HN_AUDIO_CHANGE_DEFAULT;
        break;
      case B_MEDIA_SERVER_STARTED:
        reason = HN_AUDIO_CHANGE_SERVER;
        break;
      case B_MEDIA_NODE_CREATED:
      case B_MEDIA_NODE_DELETED:
        reason = HN_AUDIO_CHANGE_NODES;
        break;
      default:
        BLooper::MessageReceived(msg);
        return;
    }
    hn_audio_change_fn cb = nullptr;
    void* ctx = nullptr;
    {
      std::lock_guard<std::mutex> l(g_audio_mutex);
      cb = cb_;
      ctx = ctx_;
    }
    if (cb && !g_shutting_down.load(std::memory_order_relaxed)) {
      cb(ctx, reason);
    }
  }
  hn_audio_change_fn cb_ = nullptr;
  void* ctx_ = nullptr;
};

HnMediaWatcherLooper* g_media_watcher = nullptr;

// Detaches the watcher (call with g_audio_mutex held) and returns it; the
// caller must then finish stopping it with FinishStopMediaWatcher() after
// releasing g_audio_mutex.
HnMediaWatcherLooper* DetachMediaWatcherLocked() {
  HnMediaWatcherLooper* w = g_media_watcher;
  g_media_watcher = nullptr;
  if (w) {
    w->cb_ = nullptr;
    w->ctx_ = nullptr;
  }
  return w;
}

// StopWatching() and Quit() can wait for the watcher looper, and the watcher
// looper takes g_audio_mutex in MessageReceived() for every media notification
// (a node-created notification usually arrives right after StartWatching).
// Doing this while holding g_audio_mutex deadlocks from time to time: the
// caller holds the mutex and waits for the looper, the looper waits for the
// mutex. Seen on R5 as audio_watch_changes(NULL), or the process exit after it,
// never returning.
void FinishStopMediaWatcher(HnMediaWatcherLooper* w) {
  if (!w) return;
  if (BMediaRoster::IsRunning()) {
    BMediaRoster* roster = BMediaRoster::CurrentRoster();
    if (roster) roster->StopWatching(BMessenger(w));
  }
  if (w->Lock()) w->Quit();
}

int AudioWatchChanges(hn_audio_change_fn cb, void* ctx) {
  HnMediaWatcherLooper* stopped = nullptr;
  {
    std::lock_guard<std::mutex> l(g_audio_mutex);
    if (!cb) {
      stopped = DetachMediaWatcherLocked();
    } else if (!g_media_watcher) {
      if (!BMediaRoster::IsRunning()) return -1;
      status_t err = B_OK;
      BMediaRoster* roster = BMediaRoster::Roster(&err);
      if (!roster || err != B_OK) return -1;
      HnMediaWatcherLooper* w = new HnMediaWatcherLooper();
      w->cb_ = cb;
      w->ctx_ = ctx;
      w->Run();
      if (roster->StartWatching(BMessenger(w)) != B_OK) {
        if (w->Lock()) w->Quit();
        return -1;
      }
      g_media_watcher = w;
    } else {
      g_media_watcher->cb_ = cb;
      g_media_watcher->ctx_ = ctx;
    }
  }
  if (!cb) {
    FinishStopMediaWatcher(stopped);
    return 0;
  }
  return 0;
}

int ScreenCapture(int draw_cursor, hn_screen_frame* out) {
  if (!out || out->struct_size < sizeof(hn_screen_frame)) return -1;
  out->width = 0;
  out->height = 0;
  out->stride = 0;
  out->pixels = nullptr;
  if (!be_app) return -1;

  BScreen screen(B_MAIN_SCREEN_ID);
  if (!screen.IsValid()) return -1;

  BBitmap* bmp = nullptr;
  status_t err = screen.GetBitmap(&bmp, draw_cursor != 0, nullptr);
  if (err != B_OK || !bmp) return -1;

  BRect bounds = bmp->Bounds();
  int32_t w = static_cast<int32_t>(bounds.IntegerWidth()) + 1;
  int32_t h = static_cast<int32_t>(bounds.IntegerHeight()) + 1;
  if (w <= 0 || h <= 0) {
    delete bmp;
    return -1;
  }

  int32_t dst_stride = w * 4;
  size_t total = static_cast<size_t>(dst_stride) * static_cast<size_t>(h);
  uint8_t* pixels = static_cast<uint8_t*>(malloc(total));
  if (!pixels) {
    delete bmp;
    return -1;
  }

  color_space cs = bmp->ColorSpace();
  const uint8_t* src = static_cast<const uint8_t*>(bmp->Bits());
  int32_t src_stride = bmp->BytesPerRow();
  if (cs == B_RGB32 || cs == B_RGBA32) {
    for (int32_t y = 0; y < h; y++) {
      memcpy(pixels + (size_t)y * dst_stride, src + (size_t)y * src_stride,
             (size_t)dst_stride);
      // Ensure opaque alpha for B_RGB32 (app_server may leave alpha byte 0).
      if (cs == B_RGB32) {
        uint8_t* row = pixels + (size_t)y * dst_stride;
        for (int32_t x = 0; x < w; x++) row[x * 4 + 3] = 0xFF;
      }
    }
  } else if (cs == B_RGB24) {
    for (int32_t y = 0; y < h; y++) {
      const uint8_t* srow = src + (size_t)y * src_stride;
      uint8_t* drow = pixels + (size_t)y * dst_stride;
      for (int32_t x = 0; x < w; x++) {
        drow[x * 4 + 0] = srow[x * 3 + 0];
        drow[x * 4 + 1] = srow[x * 3 + 1];
        drow[x * 4 + 2] = srow[x * 3 + 2];
        drow[x * 4 + 3] = 0xFF;
      }
    }
  } else {
    free(pixels);
    delete bmp;
    return -1;
  }

  delete bmp;
  out->width = w;
  out->height = h;
  out->stride = dst_stride;
  out->pixels = pixels;
  return 0;
}

void ScreenCaptureFree(hn_screen_frame* frame) {
  if (!frame) return;
  if (frame->pixels) {
    free(frame->pixels);
    frame->pixels = nullptr;
  }
  frame->width = 0;
  frame->height = 0;
  frame->stride = 0;
}

void CloseAllAudio() {
  std::vector<hn_audio_stream*> left;
  std::vector<hn_audio_input_stream*> left_in;
  HnMediaWatcherLooper* watcher = nullptr;
  {
    std::lock_guard<std::mutex> l(g_audio_mutex);
    watcher = DetachMediaWatcherLocked();
    left.swap(g_audio_streams);
    left_in.swap(g_audio_input_streams);
  }
  FinishStopMediaWatcher(watcher);
  for (hn_audio_stream* s : left) {
    HN_LOG("audio: closing player left open at exit");
    AudioDelete(s);
  }
  for (hn_audio_input_stream* s : left_in) {
    HN_LOG("audio_in: closing recorder left open at exit");
    AudioInputDelete(s);
  }
}

// Beacon's finding (libsdl2 beacon-audio-exit-hang.patch): exit() with a
// BSoundPlayer still open hangs in libmedia's static MediaRosterUndertaker.
// This library links libmedia, so this destructor is registered later and runs
// before libmedia's.
struct AudioExitCloser {
  ~AudioExitCloser() { CloseAllAudio(); }
} g_audio_exit_closer;

// ---- Native window group (API v6, stage 11.1) ----
// BApplication and BWindow live only here. Chromium never subclasses them.
// Window hooks run on the window thread with the looper lock held; Emit()
// only copies a POD event and calls the Chromium callback, which posts a task.
// Calls from the browser UI thread lock the window themselves.

std::atomic<bool> g_own_app{false};
std::atomic<bool> g_app_stopping{false};
BApplication* g_app = nullptr;
std::mutex g_window_mu;

class HnView;
class HnWindow;

std::map<uint32_t, HnWindow*> g_windows;
hn_window_event_fn g_event_fn = nullptr;
void* g_event_ctx = nullptr;
std::atomic<int32_t> g_cursor_x{0};
std::atomic<int32_t> g_cursor_y{0};

#define HN_CURSOR_EQ(a, b) \
  static_assert(static_cast<int>(a) == static_cast<int>(b), #a)
HN_CURSOR_EQ(HN_CURSOR_SYSTEM_DEFAULT, B_CURSOR_ID_SYSTEM_DEFAULT);
HN_CURSOR_EQ(HN_CURSOR_I_BEAM, B_CURSOR_ID_I_BEAM);
HN_CURSOR_EQ(HN_CURSOR_CONTEXT_MENU, B_CURSOR_ID_CONTEXT_MENU);
HN_CURSOR_EQ(HN_CURSOR_COPY, B_CURSOR_ID_COPY);
HN_CURSOR_EQ(HN_CURSOR_CROSS_HAIR, B_CURSOR_ID_CROSS_HAIR);
HN_CURSOR_EQ(HN_CURSOR_FOLLOW_LINK, B_CURSOR_ID_FOLLOW_LINK);
HN_CURSOR_EQ(HN_CURSOR_GRAB, B_CURSOR_ID_GRAB);
HN_CURSOR_EQ(HN_CURSOR_GRABBING, B_CURSOR_ID_GRABBING);
HN_CURSOR_EQ(HN_CURSOR_HELP, B_CURSOR_ID_HELP);
HN_CURSOR_EQ(HN_CURSOR_I_BEAM_HORIZONTAL, B_CURSOR_ID_I_BEAM_HORIZONTAL);
HN_CURSOR_EQ(HN_CURSOR_MOVE, B_CURSOR_ID_MOVE);
HN_CURSOR_EQ(HN_CURSOR_NO_CURSOR, B_CURSOR_ID_NO_CURSOR);
HN_CURSOR_EQ(HN_CURSOR_NOT_ALLOWED, B_CURSOR_ID_NOT_ALLOWED);
HN_CURSOR_EQ(HN_CURSOR_PROGRESS, B_CURSOR_ID_PROGRESS);
HN_CURSOR_EQ(HN_CURSOR_RESIZE_NORTH, B_CURSOR_ID_RESIZE_NORTH);
HN_CURSOR_EQ(HN_CURSOR_RESIZE_EAST, B_CURSOR_ID_RESIZE_EAST);
HN_CURSOR_EQ(HN_CURSOR_RESIZE_SOUTH, B_CURSOR_ID_RESIZE_SOUTH);
HN_CURSOR_EQ(HN_CURSOR_RESIZE_WEST, B_CURSOR_ID_RESIZE_WEST);
HN_CURSOR_EQ(HN_CURSOR_RESIZE_NORTH_EAST, B_CURSOR_ID_RESIZE_NORTH_EAST);
HN_CURSOR_EQ(HN_CURSOR_RESIZE_NORTH_WEST, B_CURSOR_ID_RESIZE_NORTH_WEST);
HN_CURSOR_EQ(HN_CURSOR_RESIZE_SOUTH_EAST, B_CURSOR_ID_RESIZE_SOUTH_EAST);
HN_CURSOR_EQ(HN_CURSOR_RESIZE_SOUTH_WEST, B_CURSOR_ID_RESIZE_SOUTH_WEST);
HN_CURSOR_EQ(HN_CURSOR_RESIZE_NORTH_SOUTH, B_CURSOR_ID_RESIZE_NORTH_SOUTH);
HN_CURSOR_EQ(HN_CURSOR_RESIZE_EAST_WEST, B_CURSOR_ID_RESIZE_EAST_WEST);
HN_CURSOR_EQ(HN_CURSOR_RESIZE_NORTH_EAST_SOUTH_WEST,
             B_CURSOR_ID_RESIZE_NORTH_EAST_SOUTH_WEST);
HN_CURSOR_EQ(HN_CURSOR_RESIZE_NORTH_WEST_SOUTH_EAST,
             B_CURSOR_ID_RESIZE_NORTH_WEST_SOUTH_EAST);
HN_CURSOR_EQ(HN_CURSOR_ZOOM_IN, B_CURSOR_ID_ZOOM_IN);
HN_CURSOR_EQ(HN_CURSOR_ZOOM_OUT, B_CURSOR_ID_ZOOM_OUT);
HN_CURSOR_EQ(HN_CURSOR_CREATE_LINK, B_CURSOR_ID_CREATE_LINK);
#undef HN_CURSOR_EQ

class HnApplication : public BApplication {
 public:
  HnApplication(const char* signature, status_t* error)
      : BApplication(signature, error) {}
  // BApplication::Run() blocks in Loop(). BLooper::Run() spawns and returns,
  // which is what a library called from Chromium's UI thread can do.
  thread_id Start() { return BLooper::Run(); }

  // System shutdown and Deskbar "Quit" deliver B_QUIT_REQUESTED here.
  // BApplication::QuitRequested quits every window that agrees. A window that
  // returns false makes the registrar say this team is preventing shutdown.
  // Agree, after telling Chromium to shut the browser down. The native windows
  // are destroyed by the base call; a beforeunload cancel cannot keep them,
  // because the registrar is already tearing the team down.
  bool QuitRequested() override {
    if (g_app_stopping.load())
      return true;
    g_app_stopping.store(true);
    hn_window_event_fn cb = nullptr;
    void* ctx = nullptr;
    {
      std::lock_guard<std::mutex> lock(g_window_mu);
      cb = g_event_fn;
      ctx = g_event_ctx;
      g_windows.clear();
    }
    // app_stop() and window_destroy() become no-ops. Do this before the
    // callback so a re-entrant app_stop from the posted task cannot Quit twice.
    g_app = nullptr;
    g_own_app.store(false);
    if (cb) {
      hn_window_event event;
      memset(&event, 0, sizeof(event));
      event.struct_size = sizeof(event);
      event.window_id = 0;
      event.kind = HN_WINDOW_EVENT_APP_QUIT;
      cb(ctx, &event);
    }
    return BApplication::QuitRequested();
  }

  void MessageReceived(BMessage* message) override {
    if (message && (message->what == B_CLIPBOARD_CHANGED ||
                    message->what == B_SCREEN_CHANGED ||
                    message->what == B_COLORS_UPDATED ||
                    message->what == B_FONTS_UPDATED)) {
      hn_window_event_fn cb = nullptr;
      void* ctx = nullptr;
      {
        std::lock_guard<std::mutex> lock(g_window_mu);
        cb = g_event_fn;
        ctx = g_event_ctx;
      }
      if (cb) {
        hn_window_event event;
        memset(&event, 0, sizeof(event));
        event.struct_size = sizeof(event);
        event.window_id = 0;
        if (message->what == B_CLIPBOARD_CHANGED)
          event.kind = HN_WINDOW_EVENT_CLIPBOARD_CHANGED;
        else if (message->what == B_FONTS_UPDATED)
          event.kind = HN_WINDOW_EVENT_FONTS_CHANGED;
        else if (message->what == B_COLORS_UPDATED)
          event.kind = HN_WINDOW_EVENT_COLORS_CHANGED;
        else
          event.kind = HN_WINDOW_EVENT_SCREEN_CHANGED;
        if (be_clipboard)
          event.sequence = be_clipboard->SystemCount();
        cb(ctx, &event);
      }
      return;
    }
    BApplication::MessageReceived(message);
  }

  void ReadyToRun() override;
  void RefsReceived(BMessage* message) override;
  void ArgvReceived(int32 argc, char** argv) override;

 private:
  // The first ArgvReceived is the process launch. Chromium already parsed
  // that command line, so only later launches (B_SINGLE_LAUNCH) are opened
  // again through the open-URL handler.
  bool fArgvSeen = false;
};

class HnView : public BView {
 public:
  HnView(BRect frame)
      : BView(frame, "chromium", B_FOLLOW_ALL,
              B_WILL_DRAW | B_NAVIGABLE | B_INPUT_METHOD_AWARE) {
    SetViewColor(make_color(255, 255, 255));
  }

  void SetOwner(HnWindow* owner) { owner_ = owner; }
  void SetBitmap(BBitmap* bitmap) { bitmap_ = bitmap; }

  void Draw(BRect update) override {
    if (bitmap_) {
      BRect rect = update & bitmap_->Bounds();
      if (rect.IsValid())
        DrawBitmap(bitmap_, rect, rect);
    } else {
      SetHighColor(255, 255, 255);
      FillRect(update);
    }
  }

  void MouseMoved(BPoint where, uint32 code, const BMessage* drag) override;
  void MessageReceived(BMessage* message) override;

 private:
  BBitmap* bitmap_ = nullptr;
  HnWindow* owner_ = nullptr;
};

class HnWindow : public BWindow {
 public:
  HnWindow(uint32_t id, BRect frame, const char* title, window_look look,
           window_feel feel, uint32_t flags, hn_window_event_fn cb, void* ctx)
      : BWindow(frame, title, look, feel, flags),
        id_(id),
        cb_(cb),
        ctx_(ctx),
        avoid_focus_((flags & B_AVOID_FOCUS) != 0),
        kind_(HN_WINDOW_NORMAL) {
    view_ = new HnView(Bounds());
    view_->SetOwner(this);
    AddChild(view_);
    closing_.store(false);
  }

  ~HnWindow() override {
    if (view_)
      view_->SetBitmap(nullptr);
    delete bitmap_;
    bitmap_ = nullptr;
    delete cursor_;
    cursor_ = nullptr;
    delete cursor_bitmap_;
    cursor_bitmap_ = nullptr;
    delete pending_image_;
    pending_image_ = nullptr;
  }

  uint32_t id() const { return id_; }
  uint32_t parent_id() const { return parent_id_; }
  bool avoid_focus() const { return avoid_focus_; }
  uint32_t kind() const { return kind_; }
  void SetKind(uint32_t kind) { kind_ = kind; }
  bool IsMenuOrPopup() const {
    return kind_ == HN_WINDOW_MENU || kind_ == HN_WINDOW_POPUP;
  }

  void SetParentLink(uint32_t parent_id, BWindow* subset_of) {
    parent_id_ = parent_id;
    subset_of_ = subset_of;
  }

  // Caller holds this window's lock. AddToSubset locks again.
  void AttachSubset() {
    if (!subset_of_)
      return;
    if (Feel() != B_FLOATING_SUBSET_WINDOW_FEEL &&
        Feel() != B_MODAL_SUBSET_WINDOW_FEEL) {
      return;
    }
    AddToSubset(subset_of_);
  }

  void DetachSubset() {
    if (!subset_of_)
      return;
    if (Feel() == B_FLOATING_SUBSET_WINDOW_FEEL ||
        Feel() == B_MODAL_SUBSET_WINDOW_FEEL) {
      RemoveFromSubset(subset_of_);
    }
    subset_of_ = nullptr;
  }

  void FrameMoved(BPoint origin) override {
    BWindow::FrameMoved(origin);
    Emit(HN_WINDOW_EVENT_BOUNDS);
  }

  void ScreenChanged(BRect screen_size, color_space depth) override {
    BWindow::ScreenChanged(screen_size, depth);
    hn_window_event_fn cb = cb_;
    void* ctx = ctx_;
    if (!cb)
      return;
    hn_window_event event;
    memset(&event, 0, sizeof(event));
    event.struct_size = sizeof(event);
    event.window_id = 0;
    event.kind = HN_WINDOW_EVENT_SCREEN_CHANGED;
    cb(ctx, &event);
  }

  void MessageReceived(BMessage* message) override {
    if (message && message->what == kMsgStartDataDrag) {
      StartPendingDrag();
      return;
    }
    if (message && message->what == kMsgCancelDataDrag) {
      CancelDataDrag();
      return;
    }
    if (message && message->what == kMsgDeferredQuit) {
      // Hide() already ran on close so app_server could move focus to the
      // parent while this Window* was still alive. Quit on the next looper
      // tick, after that focus change has settled.
      DetachSubset();
      Quit();
      return;
    }
    BWindow::MessageReceived(message);
  }

  void FrameResized(float width, float height) override {
    BWindow::FrameResized(width, height);
    int32_t pw = 0;
    int32_t ph = 0;
    ClientPixels(&pw, &ph);
    if (bitmap_ && (pw != bitmap_w_ || ph != bitmap_h_)) {
      // Keep the previous frame in the overlapping top-left region so a
      // resize does not flash white. The idea comes from KansoOS
      // (AiLang-Author/Kanso-App-Store, Unfinished/chromium/).
      if (pw >= 1 && ph >= 1 && RecreateBitmapPreserving(pw, ph)) {
        if (view_ && !IsHidden()) {
          BRect rect = bitmap_->Bounds();
          view_->DrawBitmap(bitmap_, rect, rect);
          view_->Sync();
        } else if (view_) {
          view_->Invalidate();
        }
      } else {
        if (view_)
          view_->SetBitmap(nullptr);
        delete bitmap_;
        bitmap_ = nullptr;
        bitmap_w_ = 0;
        bitmap_h_ = 0;
        if (view_) {
          view_->SetHighColor(255, 255, 255);
          view_->FillRect(view_->Bounds());
          view_->Sync();
        }
      }
    }
    Emit(HN_WINDOW_EVENT_BOUNDS);
  }

  void WindowActivated(bool active) override {
    BWindow::WindowActivated(active);
    if (active && view_)
      view_->MakeFocus(true);
    if (!active)
      DropPointerGrab();
    Emit(HN_WINDOW_EVENT_ACTIVATION);
  }

  bool QuitRequested() override {
    // true makes this window quit itself. That is only safe while the app is
    // going away: BApplication::Quit waits until every window agrees.
    // A user click returns false so Chromium calls window_destroy, which
    // Quit()s the window without going through QuitRequested again.
    // While app_stop or system quit is in progress, do not emit close: the
    // app-quit event already asked Chromium to shut down, and a callback here
    // would run with the app lock held inside _QuitAllWindows.
    if (g_app_stopping.load() || g_shutting_down.load())
      return true;
    if (!closing_.load())
      Emit(HN_WINDOW_EVENT_CLOSE_REQUEST);
    return false;
  }

  // BWindow::DispatchMessage eats B_COMMAND_KEY (shortcuts and "always eat
  // command"), Option+Tab and Ctrl+Tab before a view sees them. Deliver keys
  // ourselves, matching WaylandWindow::DispatchMessage in the Wayland server:
  // Print Screen (scancode 0x0e) and physical Ctrl+Tab (0x26 + B_CONTROL_KEY)
  // stay with the system. Command+Tab is the browser shortcut and is forwarded.
  void DispatchMessage(BMessage* message, BHandler* target) override {
    if (!message) {
      BWindow::DispatchMessage(message, target);
      return;
    }
    switch (message->what) {
      case B_KEY_DOWN:
      case B_KEY_UP:
      case B_UNMAPPED_KEY_DOWN:
      case B_UNMAPPED_KEY_UP:
        DispatchKey(message, target);
        return;
      case B_MOUSE_DOWN:
        // SetMouseEventMask only succeeds while the current message is
        // B_MOUSE_DOWN. That covers the gesture before Chromium's SetCapture
        // round-trip. A later explicit capture uses SetEventMask.
        if (view_)
          view_->SetMouseEventMask(B_POINTER_EVENTS, B_LOCK_WINDOW_FOCUS);
        DispatchPointer(message);
        break;
      case B_MOUSE_UP:
        DispatchPointer(message);
        if (data_drag_)
          FinishDataDrag(message->WasDropped() ? 1 : 0);
        break;
      case B_MOUSE_MOVED:
        RememberCursor(message);
        if (drag_hit_ != 0) {
          ApplyDragDelta();
          break;
        }
        DispatchPointer(message);
        break;
      case B_MOUSE_WHEEL_CHANGED:
        DispatchWheel(message);
        break;
      default:
        break;
    }
    BWindow::DispatchMessage(message, target);
  }

  void Minimize(bool minimize) override {
    // Why: BWindow::Minimize() is a no-op on B_FLOATING_*_WINDOW_FEEL windows
    // (Haiku returns early for modal and floating feels), and the Deskbar only
    // lists normal and screen feels. Chromium's picture-in-picture window is
    // floating (always on top), so its Minimize button did nothing in Haiku
    // while Chromium already treated the window as minimized.
    // Workaround: while such a window is minimized, drop it to
    // B_NORMAL_WINDOW_FEEL so Haiku really minimizes it and the Deskbar lists
    // it; put B_FLOATING_ALL_WINDOW_FEEL back as soon as it is unminimized
    // (Deskbar click, Chromium restore/show), so it is on top again.
    // Cleaner fix: Haiku would let floating windows minimize and list them in
    // the Deskbar; then this feel juggling could go away.
    if (minimize && wants_floating_ && Feel() == B_FLOATING_ALL_WINDOW_FEEL &&
        !IsMinimized() && !IsHidden()) {
      SetFeel(B_NORMAL_WINDOW_FEEL);
      floating_suspended_ = true;
    }
    BWindow::Minimize(minimize);
    if (floating_suspended_ && !IsMinimized())
      ResumeFloating();
    // Floating windows ignore Minimize. Report the flag Haiku actually stored.
    EmitState();
  }

  // Caller holds the lock.
  void ResumeFloating() {
    if (!floating_suspended_)
      return;
    floating_suspended_ = false;
    if (wants_floating_ && Feel() == B_NORMAL_WINDOW_FEEL)
      SetFeel(B_FLOATING_ALL_WINDOW_FEEL);
  }

  void Zoom(BPoint origin, float width, float height) override {
    float old_w = Bounds().Width();
    float old_h = Bounds().Height();
    BWindow::Zoom(origin, width, height);
    if (!fullscreen_) {
      float area_old = old_w * old_h;
      float area_new = width * height;
      if (area_new > area_old + 1.f)
        maximized_ = true;
      else if (area_new + 1.f < area_old)
        maximized_ = false;
    }
    EmitState();
  }

  void FocusContent() {
    if (view_)
      view_->MakeFocus(true);
  }

  void SetCapture(int capture) {
    capture_ = capture != 0;
    if (!view_)
      return;
    if (capture_) {
      view_->SetMouseEventMask(B_POINTER_EVENTS, B_LOCK_WINDOW_FOCUS);
      view_->SetEventMask(B_POINTER_EVENTS, B_LOCK_WINDOW_FOCUS);
    } else if (drag_hit_ == 0) {
      view_->SetEventMask(0, 0);
    }
  }

  void SetCursorStandard(int cursor_id) {
    if (cursor_id < static_cast<int>(B_CURSOR_ID_SYSTEM_DEFAULT) ||
        cursor_id > static_cast<int>(B_CURSOR_ID_CREATE_LINK))
      cursor_id = B_CURSOR_ID_SYSTEM_DEFAULT;
    BCursor* next = new BCursor(static_cast<BCursorID>(cursor_id));
    if (next->InitCheck() != B_OK) {
      delete next;
      return;
    }
    AdoptCursor(next, nullptr);
  }

  int SetCursorBitmap(int32_t width, int32_t height, int32_t hotspot_x,
                      int32_t hotspot_y, const uint8_t* bgra, int32_t stride) {
    if (!bgra || width < 1 || height < 1 || width > 512 || height > 512)
      return 1;
    if (stride < width * 4)
      return 1;
    BBitmap* bitmap = new BBitmap(BRect(0, 0, width - 1, height - 1), B_RGBA32);
    if (!bitmap || bitmap->InitCheck() != B_OK || bitmap->LockBits() != B_OK) {
      delete bitmap;
      return 1;
    }
    uint8_t* dst = static_cast<uint8_t*>(bitmap->Bits());
    int32_t bpr = bitmap->BytesPerRow();
    if (!dst || bpr < width * 4) {
      bitmap->UnlockBits();
      delete bitmap;
      return 1;
    }
    for (int32_t row = 0; row < height; row++) {
      memcpy(dst + static_cast<size_t>(row) * static_cast<size_t>(bpr),
             bgra + static_cast<size_t>(row) * static_cast<size_t>(stride),
             static_cast<size_t>(width) * 4);
    }
    bitmap->UnlockBits();
    BCursor* next = new BCursor(bitmap, BPoint(hotspot_x, hotspot_y));
    if (next->InitCheck() != B_OK) {
      delete next;
      delete bitmap;
      return 1;
    }
    AdoptCursor(next, bitmap);
    return 0;
  }

  void ApplyMinimize(int minimize) { Minimize(minimize != 0); }

  void ApplyMaximize() {
    if (fullscreen_ || maximized_)
      return;
    if (IsMinimized())
      Minimize(false);
    BWindow::Zoom();
  }

  void ApplyRestore() {
    suppress_state_++;
    if (IsMinimized())
      Minimize(false);
    bool was_max = maximized_;
    if (fullscreen_) {
      was_max = pre_fullscreen_maximized_;
      ApplyFullscreen(0);
    }
    if (was_max && maximized_)
      BWindow::Zoom();
    maximized_ = false;
    fullscreen_ = false;
    suppress_state_--;
    EmitState();
  }

  void ApplyFullscreen(int fullscreen) {
    bool on = fullscreen != 0;
    if (on == fullscreen_)
      return;
    if (on) {
      pre_fullscreen_maximized_ = maximized_;
      saved_frame_ = Frame();
      saved_look_ = Look();
      fullscreen_ = true;
      maximized_ = false;
      BScreen screen(this);
      BRect frame = screen.IsValid() ? screen.Frame() : Frame();
      SetLook(B_NO_BORDER_WINDOW_LOOK);
      MoveTo(frame.LeftTop());
      // Width() is the coordinate width ResizeTo expects (pixel count - 1).
      ResizeTo(frame.Width(), frame.Height());
    } else {
      fullscreen_ = false;
      SetLook(saved_look_);
      MoveTo(saved_frame_.LeftTop());
      ResizeTo(saved_frame_.Width(), saved_frame_.Height());
      maximized_ = pre_fullscreen_maximized_;
    }
    EmitState();
  }

  void ApplySizeLimits(int32_t min_w, int32_t max_w, int32_t min_h,
                       int32_t max_h) {
    float minwf = min_w < 0 ? 0.f : static_cast<float>(min_w);
    float minhf = min_h < 0 ? 0.f : static_cast<float>(min_h);
    float maxwf = max_w <= 0 ? 32767.f : static_cast<float>(max_w);
    float maxhf = max_h <= 0 ? 32767.f : static_cast<float>(max_h);
    if (maxwf < minwf)
      maxwf = minwf;
    if (maxhf < minhf)
      maxhf = minhf;
    SetSizeLimits(minwf, maxwf, minhf, maxhf);
  }

  void ApplyFloating(int floating) {
    // Subset popups and modal dialogs keep the feel chosen at create time.
    if (Feel() == B_FLOATING_SUBSET_WINDOW_FEEL ||
        Feel() == B_FLOATING_APP_WINDOW_FEEL ||
        Feel() == B_MODAL_SUBSET_WINDOW_FEEL ||
        Feel() == B_MODAL_APP_WINDOW_FEEL) {
      return;
    }
    wants_floating_ = floating != 0;
    if (floating_suspended_ && IsMinimized()) {
      // Minimized as a normal window right now; the requested feel comes back
      // when it is unminimized.
      floating_suspended_ = wants_floating_;
      return;
    }
    floating_suspended_ = false;
    SetFeel(floating ? B_FLOATING_ALL_WINDOW_FEEL : B_NORMAL_WINDOW_FEEL);
  }

  void NoteNativeFrame(int native_frame) {
    if (Feel() != B_NORMAL_WINDOW_FEEL &&
        Feel() != B_MODAL_SUBSET_WINDOW_FEEL &&
        Feel() != B_MODAL_APP_WINDOW_FEEL) {
      return;
    }
    window_look look =
        native_frame ? B_TITLED_WINDOW_LOOK : B_NO_BORDER_WINDOW_LOOK;
    if (fullscreen_)
      saved_look_ = look;
    else
      SetLook(look);
  }

  void BeginDrag(int hit) {
    if (hit < HN_DRAG_MOVE || hit > HN_DRAG_BOTTOM_RIGHT)
      return;
    BPoint where;
    uint32 buttons = 0;
    if (get_mouse(&where, &buttons) != B_OK)
      return;
    if ((buttons & B_PRIMARY_MOUSE_BUTTON) == 0)
      return;
    drag_hit_ = hit;
    drag_frame_ = Frame();
    drag_mouse_ = where;
    g_cursor_x.store(PixelOf(where.x));
    g_cursor_y.store(PixelOf(where.y));
    if (view_)
      view_->SetEventMask(B_POINTER_EVENTS, B_LOCK_WINDOW_FOCUS);
  }

  void MarkClosing() { closing_.store(true); }

  void InvalidateView() {
    if (view_)
      view_->Invalidate();
  }

  // Caller holds the window lock. Replaces bitmap_ with |width| x |height|,
  // copying min(old,new) top-left pixels and filling only newly exposed
  // right/bottom margins with white. Draw must not see a deleted bitmap:
  // the view pointer is cleared, then pointed at the new bitmap, then the
  // old one is deleted. Returns false on allocation or LockBits failure.
  bool RecreateBitmapPreserving(int32_t width, int32_t height) {
    if (width < 1 || height < 1)
      return false;
    BBitmap* next = new BBitmap(BRect(0, 0, width - 1, height - 1), B_RGBA32);
    if (!next || next->InitCheck() != B_OK) {
      delete next;
      return false;
    }
    if (next->LockBits() != B_OK) {
      delete next;
      return false;
    }
    uint8_t* dst = static_cast<uint8_t*>(next->Bits());
    int32_t dst_bpr = next->BytesPerRow();
    if (!dst || dst_bpr < width * 4) {
      next->UnlockBits();
      delete next;
      return false;
    }
    int32_t copy_w = 0;
    int32_t copy_h = 0;
    if (bitmap_ && bitmap_w_ > 0 && bitmap_h_ > 0 &&
        bitmap_->LockBits() == B_OK) {
      uint8_t* src = static_cast<uint8_t*>(bitmap_->Bits());
      int32_t src_bpr = bitmap_->BytesPerRow();
      if (src && src_bpr >= bitmap_w_ * 4) {
        copy_w = std::min(bitmap_w_, width);
        copy_h = std::min(bitmap_h_, height);
        for (int32_t row = 0; row < copy_h; row++) {
          memcpy(dst + static_cast<size_t>(row) * static_cast<size_t>(dst_bpr),
                 src + static_cast<size_t>(row) * static_cast<size_t>(src_bpr),
                 static_cast<size_t>(copy_w) * 4);
        }
      }
      bitmap_->UnlockBits();
    }
    if (width > copy_w) {
      int32_t margin = width - copy_w;
      for (int32_t row = 0; row < height; row++) {
        memset(dst + static_cast<size_t>(row) * static_cast<size_t>(dst_bpr) +
                   static_cast<size_t>(copy_w) * 4,
               0xff, static_cast<size_t>(margin) * 4);
      }
    }
    if (height > copy_h) {
      for (int32_t row = copy_h; row < height; row++) {
        memset(dst + static_cast<size_t>(row) * static_cast<size_t>(dst_bpr),
               0xff, static_cast<size_t>(copy_w) * 4);
      }
    }
    next->UnlockBits();

    if (view_)
      view_->SetBitmap(nullptr);
    BBitmap* old = bitmap_;
    bitmap_ = next;
    bitmap_w_ = width;
    bitmap_h_ = height;
    if (view_)
      view_->SetBitmap(bitmap_);
    delete old;
    return true;
  }

  // Caller holds the window lock. 0 copied, 1 dropped.
  int Present(const uint8_t* pixels, int32_t width, int32_t height,
              int32_t stride, int32_t dx, int32_t dy, int32_t dw, int32_t dh) {
    int32_t pw = 0;
    int32_t ph = 0;
    ClientPixels(&pw, &ph);
    if (!pixels || width < 1 || height < 1 || width > 16384 || height > 16384)
      return 1;
    if (stride < width * 4)
      return 1;
    if (pw != width || ph != height) {
      HN_LOG("present drop window %u size %d x %d buffer %d x %d", id_, pw, ph,
             width, height);
      return 1;
    }
    if (dw <= 0 || dh <= 0) {
      dx = 0;
      dy = 0;
      dw = width;
      dh = height;
    }
    if (dx < 0) {
      dw += dx;
      dx = 0;
    }
    if (dy < 0) {
      dh += dy;
      dy = 0;
    }
    if (dx + dw > width)
      dw = width - dx;
    if (dy + dh > height)
      dh = height - dy;
    if (dw <= 0 || dh <= 0)
      return 0;

    bool fresh = false;
    bool replaced = false;
    if (!bitmap_ || bitmap_w_ != width || bitmap_h_ != height) {
      // FrameResized already rebuilt the bitmap to the new client size, so
      // a matching present reuses it and a partial damage rect cannot wipe
      // the preserved pixels. If Present still has to replace a stale
      // bitmap, carry the overlapping content over instead of a white fill.
      if (bitmap_) {
        if (!RecreateBitmapPreserving(width, height))
          return 1;
        replaced = true;
      } else {
        bitmap_ = new BBitmap(BRect(0, 0, width - 1, height - 1), B_RGBA32);
        if (!bitmap_ || bitmap_->InitCheck() != B_OK) {
          delete bitmap_;
          bitmap_ = nullptr;
          bitmap_w_ = 0;
          bitmap_h_ = 0;
          return 1;
        }
        bitmap_w_ = width;
        bitmap_h_ = height;
        if (view_)
          view_->SetBitmap(bitmap_);
        fresh = true;
      }
    }
    if (bitmap_->LockBits() != B_OK)
      return 1;
    uint8_t* dst = static_cast<uint8_t*>(bitmap_->Bits());
    int32_t bpr = bitmap_->BytesPerRow();
    if (!dst || bpr < width * 4) {
      bitmap_->UnlockBits();
      return 1;
    }
    if (fresh) {
      for (int32_t row = 0; row < height; row++) {
        memset(dst + static_cast<size_t>(row) * static_cast<size_t>(bpr), 0xff,
               static_cast<size_t>(width) * 4);
      }
    }
    for (int32_t row = dy; row < dy + dh; row++) {
      memcpy(dst + static_cast<size_t>(row) * static_cast<size_t>(bpr) +
                 static_cast<size_t>(dx) * 4,
             pixels + static_cast<size_t>(row) * static_cast<size_t>(stride) +
                 static_cast<size_t>(dx) * 4,
             static_cast<size_t>(dw) * 4);
    }
    bitmap_->UnlockBits();

    if (!IsHidden() && view_) {
      if (replaced) {
        BRect full = bitmap_->Bounds();
        view_->DrawBitmap(bitmap_, full, full);
      } else {
        BRect rect(dx, dy, dx + dw - 1, dy + dh - 1);
        view_->DrawBitmap(bitmap_, rect, rect);
      }
      view_->Sync();
    } else if (view_) {
      view_->Invalidate();
    }
    return 0;
  }

 private:
  static int32_t PixelOf(float v) { return static_cast<int32_t>(floorf(v)); }

  void ClientPixels(int32_t* w, int32_t* h) const {
    BRect frame = Frame();
    *w = frame.IntegerWidth() + 1;
    *h = frame.IntegerHeight() + 1;
    if (*w < 1)
      *w = 0;
    if (*h < 1)
      *h = 0;
  }

  void BeginEvent(hn_window_event* event, int kind) const {
    memset(event, 0, sizeof(*event));
    event->struct_size = sizeof(*event);
    event->window_id = id_;
    event->kind = kind;
    ClientPixels(&event->width, &event->height);
  }

  void Send(const hn_window_event& event) {
    if (cb_)
      cb_(ctx_, &event);
  }

  void Emit(int kind) {
    hn_window_event event;
    BeginEvent(&event, kind);
    BRect frame = Frame();
    event.x = static_cast<int32_t>(frame.left);
    event.y = static_cast<int32_t>(frame.top);
    event.active = IsActive() ? 1 : 0;
    Send(event);
  }

  void EmitState() {
    if (suppress_state_ > 0)
      return;
    hn_window_event event;
    BeginEvent(&event, HN_WINDOW_EVENT_STATE);
    BRect frame = Frame();
    event.x = static_cast<int32_t>(frame.left);
    event.y = static_cast<int32_t>(frame.top);
    event.active = IsActive() ? 1 : 0;
    if (IsMinimized())
      event.state = HN_STATE_MINIMIZED;
    else if (fullscreen_)
      event.state = HN_STATE_FULLSCREEN;
    else if (maximized_)
      event.state = HN_STATE_MAXIMIZED;
    else
      event.state = HN_STATE_NORMAL;
    Send(event);
  }

  void EmitPointer(int32_t x, int32_t y, int32_t buttons, int32_t changed,
                   int32_t clicks, int32_t transit, int32_t mods, int64_t when) {
    hn_window_event event;
    BeginEvent(&event, HN_WINDOW_EVENT_POINTER);
    event.x = x;
    event.y = y;
    event.buttons = buttons;
    event.changed_buttons = changed;
    event.clicks = clicks;
    event.transit = transit;
    event.modifiers = mods;
    event.when_us = when;
    Send(event);
  }

  void AdoptCursor(BCursor* next, BBitmap* bitmap) {
    // SetViewCursor reads the server token during the call. Delete the old
    // cursor only after the new one is installed.
    if (view_)
      view_->SetViewCursor(next, true);
    delete cursor_;
    delete cursor_bitmap_;
    cursor_ = next;
    cursor_bitmap_ = bitmap;
  }

  void RememberCursor(BMessage* message) {
    BPoint screen;
    if (message->FindPoint("where", &screen) != B_OK)
      return;
    g_cursor_x.store(PixelOf(screen.x));
    g_cursor_y.store(PixelOf(screen.y));
  }

  BPoint ViewPoint(BMessage* message) {
    BPoint where;
    if (message->FindPoint("be:view_where", &where) == B_OK)
      return where;
    if (message->FindPoint("where", &where) == B_OK)
      return ConvertFromScreen(where);
    return BPoint(static_cast<float>(last_x_), static_cast<float>(last_y_));
  }

  void CopyKeyBytes(BMessage* message, hn_window_event* event) {
    const void* data = nullptr;
    ssize_t size = 0;
    if (message->FindData("bytes", B_STRING_TYPE, &data, &size) != B_OK ||
        data == nullptr) {
      const char* text = nullptr;
      if (message->FindString("bytes", &text) == B_OK && text != nullptr) {
        data = text;
        size = static_cast<ssize_t>(strlen(text));
      }
    }
    if (data != nullptr && size > 0) {
      const char* bytes = static_cast<const char*>(data);
      while (size > 0 && bytes[size - 1] == '\0')
        size--;
      int n = size > 16 ? 16 : static_cast<int>(size);
      if (n > 0)
        memcpy(event->utf8, bytes, static_cast<size_t>(n));
      event->utf8_len = n;
      return;
    }
    int8 byte = 0;
    if (message->FindInt8("byte", &byte) == B_OK && byte != 0) {
      event->utf8[0] = static_cast<char>(byte);
      event->utf8_len = 1;
    }
  }

  void DispatchKey(BMessage* message, BHandler* target) {
    int32_t key = 0;
    if (message->FindInt32("key", &key) != B_OK)
      return;
    int32_t mods = 0;
    message->FindInt32("modifiers", &mods);
    if (key == 0x0e || (key == 0x26 && (mods & B_CONTROL_KEY) != 0)) {
      BWindow::DispatchMessage(message, target);
      return;
    }
    hn_window_event event;
    BeginEvent(&event, HN_WINDOW_EVENT_KEY);
    event.key_code = key;
    event.modifiers = mods;
    int32_t raw = 0;
    if (message->FindInt32("raw_char", &raw) == B_OK)
      event.raw_char = raw;
    int32_t repeat = 0;
    if (message->FindInt32("be:key_repeat", &repeat) == B_OK && repeat > 0)
      event.repeat = 1;
    int64_t when = 0;
    if (message->FindInt64("when", &when) == B_OK)
      event.when_us = when;
    CopyKeyBytes(message, &event);
    bool down = message->what == B_KEY_DOWN ||
                message->what == B_UNMAPPED_KEY_DOWN;
    event.active = down ? 1 : 0;
    Send(event);
  }

  void DispatchPointer(BMessage* message) {
    RememberCursor(message);
    BPoint where = ViewPoint(message);
    int32_t x = PixelOf(where.x);
    int32_t y = PixelOf(where.y);
    last_x_ = x;
    last_y_ = y;
    int32_t neu = buttons_;
    message->FindInt32("buttons", &neu);
    int32_t clicks = 1;
    message->FindInt32("clicks", &clicks);
    int32_t transit = B_INSIDE_VIEW;
    message->FindInt32("be:transit", &transit);
    int32_t mods = 0;
    message->FindInt32("modifiers", &mods);
    int64_t when = 0;
    message->FindInt64("when", &when);
    if (message->what == B_MOUSE_UP && drag_hit_ != 0) {
      drag_hit_ = 0;
      if (view_ && !capture_)
        view_->SetEventMask(0, 0);
    }
    int ptr_kind = HN_POINTER_MOVE;
    if (message->what == B_MOUSE_DOWN)
      ptr_kind = HN_POINTER_DOWN;
    else if (message->what == B_MOUSE_UP)
      ptr_kind = HN_POINTER_UP;
    // Only B_MOUSE_DOWN and B_MOUSE_UP start or end a click, and B_MOUSE_MOVED
    // must not overwrite buttons_: Haiku can deliver B_MOUSE_MOVED with
    // buttons=0 right before B_MOUSE_UP when the cursor moves as a button is
    // released, which previously wiped buttons_ and dropped kMouseReleased.
    int32_t changed = hn_pointer_button_diff(ptr_kind, neu, transit, &buttons_,
                                             &drag_buttons_);
    if (changed == 0) {
      if (ptr_kind != HN_POINTER_MOVE)
        return;
      EmitPointer(x, y, neu, 0, clicks, transit, mods, when);
      return;
    }
    for (int bit = 0; bit < 5; bit++) {
      int32_t mask = 1 << bit;
      if ((changed & mask) != 0)
        EmitPointer(x, y, neu, mask, clicks, transit, mods, when);
    }
  }

  void DispatchWheel(BMessage* message) {
    RememberCursor(message);
    BPoint where = ViewPoint(message);
    hn_window_event event;
    BeginEvent(&event, HN_WINDOW_EVENT_WHEEL);
    event.x = PixelOf(where.x);
    event.y = PixelOf(where.y);
    float dx = 0.f;
    float dy = 0.f;
    message->FindFloat("be:wheel_delta_x", &dx);
    message->FindFloat("be:wheel_delta_y", &dy);
    event.wheel_x = dx;
    event.wheel_y = dy;
    int32_t buttons = buttons_;
    message->FindInt32("buttons", &buttons);
    event.buttons = buttons;
    message->FindInt32("modifiers", &event.modifiers);
    int64_t when = 0;
    if (message->FindInt64("when", &when) == B_OK)
      event.when_us = when;
    Send(event);
  }

  void ApplyDragDelta() {
    BPoint now;
    uint32 buttons = 0;
    if (get_mouse(&now, &buttons) != B_OK)
      return;
    if ((buttons & B_PRIMARY_MOUSE_BUTTON) == 0) {
      drag_hit_ = 0;
      if (view_ && !capture_)
        view_->SetEventMask(0, 0);
      return;
    }
    g_cursor_x.store(PixelOf(now.x));
    g_cursor_y.store(PixelOf(now.y));
    float dx = now.x - drag_mouse_.x;
    float dy = now.y - drag_mouse_.y;
    if (drag_hit_ == HN_DRAG_MOVE) {
      MoveTo(drag_frame_.left + dx, drag_frame_.top + dy);
      return;
    }
    float min_w = 0.f;
    float max_w = 32767.f;
    float min_h = 0.f;
    float max_h = 32767.f;
    GetSizeLimits(&min_w, &max_w, &min_h, &max_h);
    bool left = drag_hit_ == HN_DRAG_LEFT || drag_hit_ == HN_DRAG_TOP_LEFT ||
                drag_hit_ == HN_DRAG_BOTTOM_LEFT;
    bool right = drag_hit_ == HN_DRAG_RIGHT || drag_hit_ == HN_DRAG_TOP_RIGHT ||
                 drag_hit_ == HN_DRAG_BOTTOM_RIGHT;
    bool top = drag_hit_ == HN_DRAG_TOP || drag_hit_ == HN_DRAG_TOP_LEFT ||
               drag_hit_ == HN_DRAG_TOP_RIGHT;
    bool bottom = drag_hit_ == HN_DRAG_BOTTOM ||
                  drag_hit_ == HN_DRAG_BOTTOM_LEFT ||
                  drag_hit_ == HN_DRAG_BOTTOM_RIGHT;
    float w = drag_frame_.Width();
    float h = drag_frame_.Height();
    if (left)
      w -= dx;
    if (right)
      w += dx;
    if (top)
      h -= dy;
    if (bottom)
      h += dy;
    if (w < min_w)
      w = min_w;
    if (w > max_w)
      w = max_w;
    if (h < min_h)
      h = min_h;
    if (h > max_h)
      h = max_h;
    if (w < 0.f)
      w = 0.f;
    if (h < 0.f)
      h = 0.f;
    BRect frame = drag_frame_;
    if (left)
      frame.left = frame.right - w;
    else
      frame.right = frame.left + w;
    if (top)
      frame.top = frame.bottom - h;
    else
      frame.bottom = frame.top + h;
    MoveTo(frame.LeftTop());
    ResizeTo(frame.Width(), frame.Height());
  }

 public:
  void SetCaret(int32_t x, int32_t y, int32_t w, int32_t h) {
    caret_x_ = x;
    caret_y_ = y;
    caret_w_ = w > 0 ? w : 1;
    caret_h_ = h > 0 ? h : 16;
  }

  void HandleIme(BMessage* message) {
    int32 opcode = -1;
    if (!message || message->FindInt32("be:opcode", &opcode) != B_OK)
      return;
    if (opcode == B_INPUT_METHOD_LOCATION_REQUEST) {
      BMessage reply(B_INPUT_METHOD_EVENT);
      reply.AddInt32("be:opcode", B_INPUT_METHOD_LOCATION_REQUEST);
      reply.AddPoint("be:location_reply",
                     BPoint(static_cast<float>(caret_x_),
                            static_cast<float>(caret_y_)));
      reply.AddFloat("be:height_reply", static_cast<float>(caret_h_));
      message->SendReply(&reply);
      return;
    }
    const char* text = "";
    message->FindString("be:string", &text);
    bool confirmed = false;
    message->FindBool("be:confirmed", &confirmed);
    int kind = HN_WINDOW_EVENT_IME_CHANGED;
    if (opcode == B_INPUT_METHOD_STARTED)
      kind = HN_WINDOW_EVENT_IME_STARTED;
    else if (opcode == B_INPUT_METHOD_STOPPED)
      kind = HN_WINDOW_EVENT_IME_STOPPED;
    hn_window_event event;
    BeginEvent(&event, kind);
    event.ime_opcode = opcode;
    event.ime_confirmed = confirmed ? 1 : 0;
    event.text = text ? text : "";
    event.text_len = static_cast<uint32_t>(strlen(event.text));
    Send(event);
  }

  void CollectDrop(BMessage* message, std::vector<hn_data_part>* parts,
                   std::vector<std::string>* mime_keep,
                   std::vector<std::vector<uint8_t>>* byte_keep,
                   std::vector<std::string>* paths,
                   std::vector<const char*>* path_ptrs) {
    if (!message)
      return;
    entry_ref ref;
    for (int32 i = 0; message->FindRef("refs", i, &ref) == B_OK; i++) {
      BPath path(&ref);
      if (path.InitCheck() == B_OK)
        paths->push_back(path.Path());
    }
    for (const std::string& path : *paths)
      path_ptrs->push_back(path.c_str());
    char* name = nullptr;
    type_code type = 0;
    for (int32 i = 0; message->GetInfo(B_ANY_TYPE, i, &name, &type) == B_OK;
         i++) {
      if (!name || strcmp(name, "refs") == 0)
        continue;
      const void* data = nullptr;
      ssize_t size = 0;
      if (message->FindData(name, type, &data, &size) != B_OK || !data ||
          size < 0) {
        continue;
      }
      mime_keep->push_back(name);
      const uint8_t* bytes = static_cast<const uint8_t*>(data);
      byte_keep->emplace_back(bytes, bytes + size);
    }
    for (size_t i = 0; i < mime_keep->size(); ++i) {
      hn_data_part part = {};
      part.mime = (*mime_keep)[i].c_str();
      part.bytes = (*byte_keep)[i].data();
      part.length = static_cast<uint32_t>((*byte_keep)[i].size());
      parts->push_back(part);
    }
  }

  void EmitDrag(int kind, BPoint where, BMessage* message) {
    std::vector<hn_data_part> parts;
    std::vector<std::string> mime_keep;
    std::vector<std::vector<uint8_t>> byte_keep;
    std::vector<std::string> paths;
    std::vector<const char*> path_ptrs;
    if (message)
      CollectDrop(message, &parts, &mime_keep, &byte_keep, &paths, &path_ptrs);
    hn_window_event event;
    BeginEvent(&event, kind);
    event.x = PixelOf(where.x);
    event.y = PixelOf(where.y);
    int32 mods = 0;
    if (message)
      message->FindInt32("modifiers", &mods);
    event.modifiers = mods;
    event.parts = parts.empty() ? nullptr : parts.data();
    event.part_count = static_cast<uint32_t>(parts.size());
    event.paths = path_ptrs.empty() ? nullptr : path_ptrs.data();
    event.path_count = static_cast<uint32_t>(path_ptrs.size());
    Send(event);
  }

  void HandleDragMoved(BPoint where, uint32 transit, const BMessage* drag) {
    BMessage copy;
    if (drag)
      copy = *drag;
    if (!drag) {
      if (drop_inside_) {
        drop_inside_ = false;
        EmitDrag(HN_WINDOW_EVENT_DRAG_LEAVE, where, nullptr);
      }
      return;
    }
    if (transit == B_EXITED_VIEW) {
      if (drop_inside_) {
        drop_inside_ = false;
        EmitDrag(HN_WINDOW_EVENT_DRAG_LEAVE, where, &copy);
      }
      return;
    }
    if (!drop_inside_) {
      drop_inside_ = true;
      EmitDrag(HN_WINDOW_EVENT_DRAG_ENTER, where, &copy);
    } else {
      EmitDrag(HN_WINDOW_EVENT_DRAG_MOTION, where, &copy);
    }
  }

  void HandleDrop(BMessage* message) {
    BPoint where = message ? message->DropPoint() : BPoint(0, 0);
    if (view_)
      view_->ConvertFromScreen(&where);
    EmitDrag(HN_WINDOW_EVENT_DRAG_DROP, where, message);
    drop_inside_ = false;
  }

  int QueueDataDrag(const hn_drag_offer* offer) {
    if (!offer || data_drag_ || pending_drag_)
      return 1;
    pending_message_ = BMessage(B_SIMPLE_DATA);
    delete pending_image_;
    pending_image_ = nullptr;
    if (offer->parts) {
      for (uint32_t i = 0; i < offer->part_count; ++i) {
        const hn_data_part& part = offer->parts[i];
        if (!part.mime)
          continue;
        pending_message_.AddData(part.mime, B_MIME_TYPE, part.bytes,
                                 part.length);
      }
    }
    if (offer->url) {
      pending_message_.AddData("text/x-url", B_MIME_TYPE, offer->url,
                               strlen(offer->url));
      pending_message_.AddString("META:url", offer->url);
      if (offer->url_title)
        pending_message_.AddString("META:title", offer->url_title);
      pending_message_.AddString("BEOS:TYPE",
                                 "application/x-vnd.Be-bookmark");
      pending_message_.AddString("be:filetypes",
                                 "application/x-vnd.Be-bookmark");
    }
    if (offer->paths) {
      for (uint32_t i = 0; i < offer->path_count; ++i) {
        if (!offer->paths[i])
          continue;
        BEntry entry(offer->paths[i]);
        entry_ref ref;
        if (entry.GetRef(&ref) == B_OK)
          pending_message_.AddRef("refs", &ref);
      }
    }
    if (offer->image_bgra && offer->image_width > 0 &&
        offer->image_height > 0 &&
        offer->image_stride >= offer->image_width * 4) {
      // The bitmap must be known to the app_server: DragMessage passes its
      // server token, and a bitmap created with B_BITMAP_NO_SERVER_LINK has
      // none, so nothing was drawn under the pointer during the drag.
      pending_image_ = new BBitmap(
          BRect(0, 0, offer->image_width - 1, offer->image_height - 1),
          B_RGBA32);
      if (pending_image_->InitCheck() != B_OK ||
          pending_image_->ImportBits(
              offer->image_bgra,
              offer->image_stride * offer->image_height, offer->image_stride,
              0, B_RGBA32) != B_OK) {
        delete pending_image_;
        pending_image_ = nullptr;
      }
    }
    pending_hotspot_ = BPoint(static_cast<float>(offer->hotspot_x),
                              static_cast<float>(offer->hotspot_y));
    pending_drag_ = true;
    BMessenger(this).SendMessage(kMsgStartDataDrag);
    return 0;
  }

  void StartPendingDrag() {
    if (!pending_drag_ || !view_ || data_drag_) {
      pending_drag_ = false;
      FinishDataDrag(0);
      return;
    }
    pending_drag_ = false;
    data_drag_ = true;
    if (pending_image_) {
      view_->DragMessage(&pending_message_, pending_image_, B_OP_ALPHA,
                         pending_hotspot_, view_);
      // BView::DragMessage takes ownership of the bitmap and deletes it
      // before returning (Haiku src/kits/interface/View.cpp). Deleting it
      // here was a double free that crashed Chrome at drag start.
      pending_image_ = nullptr;
    } else {
      BRect rect(0, 0, 16, 16);
      view_->DragMessage(&pending_message_, rect, view_);
    }
  }

  void FinishDataDrag(int dropped) {
    if (!data_drag_)
      return;
    data_drag_ = false;
    hn_window_event event;
    BeginEvent(&event, HN_WINDOW_EVENT_DRAG_FINISHED);
    event.drag_result = dropped;
    Send(event);
  }

  void CancelDataDrag() {
    if (pending_drag_) {
      pending_drag_ = false;
      delete pending_image_;
      pending_image_ = nullptr;
      FinishDataDrag(0);
      return;
    }
    // HACK(haiku): BView::DragMessage has no cancel. If the drag already
    // started, the session ends when the user releases the mouse.
    if (!data_drag_)
      FinishDataDrag(0);
  }

 private:
  void DropPointerGrab() {
    bool was_drag = drag_hit_ != 0;
    bool was_capture = capture_;
    int32_t old_buttons = buttons_;
    if (view_)
      view_->SetEventMask(0, 0);
    drag_hit_ = 0;
    capture_ = false;
    drag_buttons_ = 0;
    if (was_drag && (old_buttons & B_PRIMARY_MOUSE_BUTTON) != 0) {
      buttons_ = old_buttons & ~B_PRIMARY_MOUSE_BUTTON;
      EmitPointer(last_x_, last_y_, buttons_, B_PRIMARY_MOUSE_BUTTON, 1,
                  B_OUTSIDE_VIEW, 0, 0);
    }
    if (was_capture) {
      hn_window_event event;
      BeginEvent(&event, HN_WINDOW_EVENT_CAPTURE_LOST);
      Send(event);
    }
  }

  uint32_t id_;
  hn_window_event_fn cb_;
  void* ctx_;
  uint32_t parent_id_ = 0;
  BWindow* subset_of_ = nullptr;
  // Chromium asked for B_FLOATING_ALL_WINDOW_FEEL (always on top).
  bool wants_floating_ = false;
  // The window is minimized and was temporarily switched to
  // B_NORMAL_WINDOW_FEEL so Haiku would minimize it (see Minimize()).
  bool floating_suspended_ = false;
  bool avoid_focus_ = false;
  uint32_t kind_ = HN_WINDOW_NORMAL;
  HnView* view_ = nullptr;
  BBitmap* bitmap_ = nullptr;
  int32_t bitmap_w_ = 0;
  int32_t bitmap_h_ = 0;
  std::atomic<bool> closing_{false};
  int32_t buttons_ = 0;
  int32_t drag_buttons_ = 0;
  int32_t last_x_ = 0;
  int32_t last_y_ = 0;
  bool capture_ = false;
  int drag_hit_ = 0;
  BRect drag_frame_;
  BPoint drag_mouse_;
  bool fullscreen_ = false;
  bool maximized_ = false;
  bool pre_fullscreen_maximized_ = false;
  BRect saved_frame_;
  window_look saved_look_ = B_TITLED_WINDOW_LOOK;
  int suppress_state_ = 0;
  BCursor* cursor_ = nullptr;
  BBitmap* cursor_bitmap_ = nullptr;
  bool data_drag_ = false;
  bool drop_inside_ = false;
  bool pending_drag_ = false;
  BMessage pending_message_;
  BBitmap* pending_image_ = nullptr;
  BPoint pending_hotspot_;
  int32_t caret_x_ = 0;
  int32_t caret_y_ = 0;
  int32_t caret_w_ = 1;
  int32_t caret_h_ = 16;
};

void HnView::MouseMoved(BPoint where, uint32 code, const BMessage* drag) {
  if (owner_)
    owner_->HandleDragMoved(where, code, drag);
  BView::MouseMoved(where, code, drag);
}

void HnView::MessageReceived(BMessage* message) {
  if (owner_ && message) {
    if (message->what == B_INPUT_METHOD_EVENT) {
      owner_->HandleIme(message);
      return;
    }
    if (message->WasDropped()) {
      owner_->HandleDrop(message);
      return;
    }
  }
  BView::MessageReceived(message);
}

void ReadSignature(char* sig) {
  sig[0] = '\0';
  image_info info;
  if (get_image_info(B_APP_IMAGE, &info) == B_OK) {
    BFile file(info.name, B_READ_ONLY);
    if (file.InitCheck() == B_OK) {
      BAppFileInfo app_info(&file);
      if (app_info.GetSignature(sig) == B_OK && sig[0] != '\0')
        return;
    }
  }
  strlcpy(sig, "application/x-vnd.Chromium", B_MIME_TYPE_LENGTH);
}

HnWindow* FindWindow(uint32_t id) {
  std::lock_guard<std::mutex> lock(g_window_mu);
  auto it = g_windows.find(id);
  return it == g_windows.end() ? nullptr : it->second;
}

void AttachFilePanelParent(BFilePanel* panel, uint32_t parent_widget,
                           BWindow** subset_parent) {
  if (!panel || parent_widget == 0 || !subset_parent)
    return;
  HnWindow* parent = FindWindow(parent_widget);
  BWindow* panel_window = panel->Window();
  if (!parent || !panel_window || !panel_window->Lock())
    return;
  // The parent can close between the lookup and AddToSubset. AddToSubset
  // talks to app_server with the parent's token; a dead parent fails the call
  // and the panel stays usable.
  if (parent->Lock()) {
    panel_window->SetFeel(B_MODAL_SUBSET_WINDOW_FEEL);
    if (panel_window->AddToSubset(parent) == B_OK)
      *subset_parent = parent;
    else
      panel_window->SetFeel(B_MODAL_APP_WINDOW_FEEL);
    parent->Unlock();
  }
  panel_window->Unlock();
}

void DetachFilePanelParent(BFilePanel* panel, BWindow* subset_parent) {
  if (!panel || !subset_parent || !panel->Window())
    return;
  if (!panel->Window()->Lock())
    return;
  panel->Window()->RemoveFromSubset(subset_parent);
  panel->Window()->Unlock();
}

int AppStart() {
  if (g_own_app.load())
    return 0;
  if (be_app != nullptr)
    return 1;
  char sig[B_MIME_TYPE_LENGTH];
  ReadSignature(sig);
  status_t err = B_OK;
  HnApplication* app = new HnApplication(sig, &err);
  if (err != B_OK || app->InitCheck() != B_OK) {
    HN_LOG("app_start: BApplication failed (%ld)", static_cast<long>(err));
    if (app->Lock())
      app->Quit();
    return 2;
  }
  thread_id tid = app->Start();
  if (tid < B_OK) {
    HN_LOG("app_start: looper start failed (%ld)", static_cast<long>(tid));
    if (app->Lock())
      app->Quit();
    return 2;
  }
  g_app = app;
  g_own_app.store(true);
  g_app_stopping.store(false);
  HN_LOG("app_start: %s thread %ld", sig, static_cast<long>(tid));
  EnsureOpenFilter();
  return 0;
}

void AppStop() {
  if (!g_own_app.load())
    return;
  g_app_stopping.store(true);
  {
    std::lock_guard<std::mutex> lock(g_window_mu);
    g_windows.clear();
  }
  BApplication* app = g_app;
  g_app = nullptr;
  g_own_app.store(false);
  HN_LOG("app_stop");
  if (app && app->Lock())
    app->Quit();
}

int64_t ScreenRefreshIntervalUs() {
  BScreen screen;
  if (!screen.IsValid())
    return 0;
  display_mode mode;
  if (screen.GetMode(&mode) != B_OK)
    return 0;
  uint32_t pixel_clock = mode.timing.pixel_clock;
  uint32_t h_total = mode.timing.h_total;
  uint32_t v_total = mode.timing.v_total;
  if (pixel_clock == 0 || h_total == 0 || v_total == 0)
    return 0;
  uint64_t interval =
      static_cast<uint64_t>(h_total) * v_total * 1000ull / pixel_clock;
  // Outside ~10..300 Hz the mode is not usable as a vsync period.
  if (interval < 3333 || interval > 100000)
    return 0;
  return static_cast<int64_t>(interval);
}

void ScreenFrame(int32_t* x, int32_t* y, int32_t* width, int32_t* height) {
  *x = 0;
  *y = 0;
  *width = 1920;
  *height = 1080;
  BScreen screen;
  if (!screen.IsValid())
    return;
  BRect frame = screen.Frame();
  *x = static_cast<int32_t>(frame.left);
  *y = static_cast<int32_t>(frame.top);
  int32_t w = frame.IntegerWidth() + 1;
  int32_t h = frame.IntegerHeight() + 1;
  if (w > 0)
    *width = w;
  if (h > 0)
    *height = h;
}

bool SizeFits(int32_t value, int32_t span) {
  if (span < 1)
    return false;
  int64_t end = static_cast<int64_t>(value) + span - 1;
  return end <= INT32_MAX && end >= INT32_MIN;
}

int WindowCreate(uint32_t id, int32_t x, int32_t y, int32_t width,
                 int32_t height, const char* title, int native_frame,
                 hn_window_event_fn cb, void* ctx) {
  if (!g_own_app.load() || g_app_stopping.load() || g_shutting_down.load())
    return 2;
  if (id == 0 || width < 1 || height < 1 || width > 16384 || height > 16384)
    return 1;
  if (!SizeFits(x, width) || !SizeFits(y, height))
    return 1;
  if (!title || !title[0])
    title = "Chromium";
  std::lock_guard<std::mutex> lock(g_window_mu);
  if (g_windows.find(id) != g_windows.end())
    return 1;
  window_look look =
      native_frame ? B_TITLED_WINDOW_LOOK : B_NO_BORDER_WINDOW_LOOK;
  BRect frame(static_cast<float>(x), static_cast<float>(y),
              static_cast<float>(x + width - 1),
              static_cast<float>(y + height - 1));
  HnWindow* window =
      new HnWindow(id, frame, title, look, B_NORMAL_WINDOW_FEEL, 0, cb, ctx);
  g_windows[id] = window;
  g_event_fn = cb;
  g_event_ctx = ctx;
  HN_LOG("window %u create %d,%d %dx%d look %d", id, x, y, width, height,
         native_frame);
  return 0;
}

// Walk |parent_id| until a live normal-feel window. AddToSubset rejects any
// other feel (Window.cpp), and a submenu's parent is often another menu.
HnWindow* NormalAncestorLocked(uint32_t parent_id) {
  for (int hops = 0; hops < 32 && parent_id != 0; hops++) {
    auto it = g_windows.find(parent_id);
    if (it == g_windows.end() || it->second == nullptr)
      return nullptr;
    HnWindow* window = it->second;
    window_feel feel = B_NORMAL_WINDOW_FEEL;
    if (window->Lock()) {
      feel = window->Feel();
      window->Unlock();
    }
    if (feel == B_NORMAL_WINDOW_FEEL)
      return window;
    parent_id = window->parent_id();
  }
  return nullptr;
}

int WindowCreateEx(uint32_t id, const hn_window_create_params* params,
                   hn_window_event_fn cb, void* ctx) {
  if (!params ||
      params->struct_size < offsetof(hn_window_create_params, title) +
                                sizeof(params->title)) {
    return 1;
  }
  int32_t width = params->width < 1 ? 1 : params->width;
  int32_t height = params->height < 1 ? 1 : params->height;
  if (!g_own_app.load() || g_app_stopping.load() || g_shutting_down.load())
    return 2;
  if (id == 0 || width > 16384 || height > 16384)
    return 1;
  if (!SizeFits(params->x, width) || !SizeFits(params->y, height))
    return 1;
  const char* title = params->title;
  if (!title || !title[0])
    title = "Chromium";

  std::lock_guard<std::mutex> lock(g_window_mu);
  if (g_windows.find(id) != g_windows.end())
    return 1;

  HnWindow* subset_parent = NormalAncestorLocked(params->parent_widget);
  int look = HN_LOOK_TITLED;
  int feel = HN_FEEL_NORMAL;
  uint32_t flags = 0;
  hn_window_style(params->kind, subset_parent ? 1 : 0, params->activatable,
                  params->native_frame, &look, &feel, &flags);
  // Tooltips, menus, popups, bubbles and the drag image get a floating-app or
  // floating-subset feel. Haiku stacks B_FLOATING_ALL_WINDOW_FEEL windows
  // (picture-in-picture, always on top) above both, so a tooltip of a
  // picture-in-picture button, and menus or bubbles over it, were drawn under
  // the picture-in-picture window. Put these transient windows in the
  // floating-all layer as well; a new window of that layer is placed in front
  // of the others of the layer, and they keep B_AVOID_FOCUS, so showing one
  // does not take focus. They are no longer subsets (AddToSubset needs a
  // subset feel), which only matters for hiding them with their parent.
  // A parentless activatable popup is a frameless top-level window and keeps
  // its normal feel.
  const bool frameless_toplevel = params->kind == HN_WINDOW_POPUP &&
                                  subset_parent == nullptr &&
                                  params->activatable;
  if (!frameless_toplevel &&
      (params->kind == HN_WINDOW_TOOLTIP || params->kind == HN_WINDOW_MENU ||
       params->kind == HN_WINDOW_POPUP || params->kind == HN_WINDOW_BUBBLE ||
       params->kind == HN_WINDOW_DRAG)) {
    feel = B_FLOATING_ALL_WINDOW_FEEL;
  }

  BRect frame(static_cast<float>(params->x), static_cast<float>(params->y),
              static_cast<float>(params->x + width - 1),
              static_cast<float>(params->y + height - 1));
  HnWindow* window =
      new HnWindow(id, frame, title, static_cast<window_look>(look),
                   static_cast<window_feel>(feel), flags, cb, ctx);
  window->SetKind(params->kind);
  window->SetParentLink(params->parent_widget, subset_parent);
  g_windows[id] = window;
  g_event_fn = cb;
  g_event_ctx = ctx;
  // Constructor leaves the window locked. AddToSubset takes the lock itself.
  window->AttachSubset();
  HN_LOG("window %u create_ex kind %u parent %u %d,%d %dx%d feel %d", id,
         params->kind, params->parent_widget, params->x, params->y, width,
         height, feel);
  return 0;
}

void WindowDestroy(uint32_t id) {
  HnWindow* window = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_window_mu);
    auto it = g_windows.find(id);
    if (it == g_windows.end())
      return;
    window = it->second;
    g_windows.erase(it);
    // Drop subset links before the BWindow dies, both for this window and for
    // any window that named it as the subset parent.
    for (auto& entry : g_windows) {
      if (entry.second && entry.second->parent_id() == id)
        entry.second->DetachSubset();
    }
  }
  HN_LOG("window %u destroy", id);
  window->MarkClosing();
  const bool defer_quit = window->IsMenuOrPopup() && !g_app_stopping.load() &&
                          !g_shutting_down.load();
  bool hidden = true;
  if (window->Lock()) {
    hidden = window->IsHidden();
    window->Unlock();
  }
  // Hide first so app_server can give focus back to the parent while this
  // BWindow is still alive. Immediate Quit() of a menu races that activation
  // and can leave Desktop::fFocus pointing at a destroyed Window (#19134).
  if (!hidden)
    window->Hide();
  if (defer_quit) {
    BMessenger(window).SendMessage(kMsgDeferredQuit);
    return;
  }
  if (window->Lock()) {
    window->DetachSubset();
    window->Quit();
  }
}

void WindowShow(uint32_t id) {
  HnWindow* window = FindWindow(id);
  if (!window)
    return;
  // The constructor leaves the window locked. A nested Lock/Unlock here drops
  // only the extra count, so the first Show() can still consume that lock in
  // BLooper::Run(). Do not hold a lock across Show() itself.
  // Show() always decrements fShowLevel. A second call while the window is
  // already visible would push it negative, so only show a hidden window.
  bool hidden = false;
  if (window->Lock()) {
    hidden = window->IsHidden();
    window->Unlock();
  }
  if (hidden)
    window->Show();
  if (window->Lock()) {
    if (!window->avoid_focus())
      window->FocusContent();
    window->InvalidateView();
    window->Unlock();
  }
}

void WindowHide(uint32_t id) {
  HnWindow* window = FindWindow(id);
  if (!window || !window->Lock())
    return;
  bool hidden = window->IsHidden();
  window->Unlock();
  if (!hidden)
    window->Hide();
}

void WindowSetTitle(uint32_t id, const char* title) {
  HnWindow* window = FindWindow(id);
  if (!window)
    return;
  if (!title)
    title = "";
  window->SetTitle(title);
}

void WindowSetBounds(uint32_t id, int32_t x, int32_t y, int32_t width,
                     int32_t height) {
  HnWindow* window = FindWindow(id);
  if (width < 1)
    width = 1;
  if (height < 1)
    height = 1;
  if (!window || width > 16384 || height > 16384)
    return;
  if (!SizeFits(x, width) || !SizeFits(y, height))
    return;
  window->MoveTo(static_cast<float>(x), static_cast<float>(y));
  window->ResizeTo(static_cast<float>(width - 1), static_cast<float>(height - 1));
}

void WindowSetNativeFrame(uint32_t id, int native_frame) {
  HnWindow* window = FindWindow(id);
  if (!window || !window->Lock())
    return;
  window->NoteNativeFrame(native_frame);
  window->Unlock();
}

void WindowActivate(uint32_t id, int active) {
  HnWindow* window = FindWindow(id);
  if (!window)
    return;
  if (active) {
    bool already = false;
    if (window->Lock()) {
      already = window->IsActive();
      window->Unlock();
    }
    if (already)
      return;
  }
  window->Activate(active != 0);
}

int WindowPresent(uint32_t id, const uint8_t* pixels, int32_t width,
                  int32_t height, int32_t stride, int32_t dx, int32_t dy,
                  int32_t dw, int32_t dh) {
  HnWindow* window = FindWindow(id);
  if (!window || !window->Lock())
    return 1;
  int rc = window->Present(pixels, width, height, stride, dx, dy, dw, dh);
  window->Unlock();
  return rc;
}

template <typename Fn>
void WithWindow(uint32_t id, Fn fn) {
  HnWindow* window = FindWindow(id);
  if (!window || !window->Lock())
    return;
  fn(window);
  window->Unlock();
}

void WindowSetCapture(uint32_t id, int capture) {
  WithWindow(id, [capture](HnWindow* window) { window->SetCapture(capture); });
}

void WindowSetCursor(uint32_t id, int cursor_id) {
  WithWindow(id, [cursor_id](HnWindow* window) {
    window->SetCursorStandard(cursor_id);
  });
}

int WindowSetCursorBitmap(uint32_t id, int32_t width, int32_t height,
                          int32_t hotspot_x, int32_t hotspot_y,
                          const uint8_t* bgra, int32_t stride) {
  HnWindow* window = FindWindow(id);
  if (!window || !window->Lock())
    return 1;
  int rc = window->SetCursorBitmap(width, height, hotspot_x, hotspot_y, bgra,
                                   stride);
  window->Unlock();
  return rc;
}

void WindowMinimize(uint32_t id, int minimize) {
  WithWindow(id, [minimize](HnWindow* window) {
    window->ApplyMinimize(minimize);
  });
}

// 1 if Haiku has the window minimized. Lets Chromium check synchronously that
// a minimize request really took effect before it treats the window as
// minimized.
int WindowIsMinimized(uint32_t id) {
  int minimized = 0;
  WithWindow(id, [&minimized](HnWindow* window) {
    minimized = window->IsMinimized() ? 1 : 0;
  });
  return minimized;
}

int WindowIsActive(uint32_t id) {
  int active = 0;
  WithWindow(id, [&active](HnWindow* window) {
    active = window->IsActive() ? 1 : 0;
  });
  return active;
}

void WindowMaximize(uint32_t id) {
  WithWindow(id, [](HnWindow* window) { window->ApplyMaximize(); });
}

void WindowRestore(uint32_t id) {
  WithWindow(id, [](HnWindow* window) { window->ApplyRestore(); });
}

void WindowSetFullscreen(uint32_t id, int fullscreen) {
  WithWindow(id, [fullscreen](HnWindow* window) {
    window->ApplyFullscreen(fullscreen);
  });
}

void WindowSetSizeLimits(uint32_t id, int32_t min_w, int32_t max_w, int32_t min_h,
                         int32_t max_h) {
  WithWindow(id, [=](HnWindow* window) {
    window->ApplySizeLimits(min_w, max_w, min_h, max_h);
  });
}

void WindowSetFloating(uint32_t id, int floating) {
  WithWindow(id, [floating](HnWindow* window) { window->ApplyFloating(floating); });
}

// get_mouse() talks to app_server. Once this shim's BApplication has stopped
// (QuitRequested, app_stop or shutdown) the app_server connection is gone and
// get_mouse() does not fail: libbe calls debugger("You need to have a valid
// app_server connection first!"), which froze the browser on quit. Chromium
// still asks for the cursor position while it tears down, so answer with the
// last position seen instead.
bool AppServerUsable() {
  return be_app != nullptr && !g_app_stopping.load() &&
         !g_shutting_down.load();
}

void WindowBeginDrag(uint32_t id, int hit) {
  WithWindow(id, [hit](HnWindow* window) { window->BeginDrag(hit); });
}

void WindowMoveCursor(int32_t x, int32_t y) {
  if (!AppServerUsable())
    return;
  set_mouse_position(x, y);
  g_cursor_x.store(x);
  g_cursor_y.store(y);
}

void ScreenCursorPosition(int32_t* x, int32_t* y) {
  BPoint where;
  uint32 buttons = 0;
  if (AppServerUsable() && get_mouse(&where, &buttons) == B_OK) {
    int32_t sx = static_cast<int32_t>(floorf(where.x));
    int32_t sy = static_cast<int32_t>(floorf(where.y));
    g_cursor_x.store(sx);
    g_cursor_y.store(sy);
  }
  if (x)
    *x = g_cursor_x.load();
  if (y)
    *y = g_cursor_y.load();
}

int64_t KeyRepeatDelayUs() {
  bigtime_t delay = 0;
  if (get_key_repeat_delay(&delay) != B_OK)
    return 0;
  return static_cast<int64_t>(delay);
}

int32_t KeyRepeatRate() {
  int32 rate = 0;
  if (get_key_repeat_rate(&rate) != B_OK)
    return 0;
  return rate;
}

bool ClipboardReady() {
  return g_own_app.load() && be_app != nullptr && be_clipboard != nullptr;
}

int CopyOut(const void* src, uint32_t src_len, void* out, uint32_t* inout_len) {
  if (!inout_len)
    return 1;
  if (!out || *inout_len < src_len) {
    *inout_len = src_len;
    return 1;
  }
  if (src_len > 0 && src)
    memcpy(out, src, src_len);
  *inout_len = src_len;
  return 0;
}

int HexDigitValue(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F')
    return 10 + (c - 'A');
  return -1;
}

std::string EncodeFileUri(const std::string& path) {
  static const char kHex[] = "0123456789ABCDEF";
  std::string out = "file://";
  out.reserve(out.size() + path.size() + 16);
  for (unsigned char c : path) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '/' || c == '-' || c == '_' ||
        c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[(c >> 4) & 0x0f]);
      out.push_back(kHex[c & 0x0f]);
    }
  }
  return out;
}

bool DecodeFileUriLine(const std::string& line, std::string* out_path) {
  size_t start = 0;
  size_t end = line.size();
  while (end > start && (line[end - 1] == '\r' || line[end - 1] == '\n'))
    --end;
  if (start == end || line[start] == '#')
    return false;
  std::string trimmed = line.substr(start, end - start);
  size_t path_pos = 0;
  if (trimmed.compare(0, 7, "file://") == 0) {
    path_pos = 7;
    if (trimmed.compare(path_pos, 10, "localhost/") == 0)
      path_pos += 9;
    else if (path_pos >= trimmed.size() || trimmed[path_pos] != '/')
      return false;
  } else {
    return false;
  }
  std::string decoded;
  decoded.reserve(trimmed.size() - path_pos);
  for (size_t i = path_pos; i < trimmed.size(); ++i) {
    if (trimmed[i] == '%' && i + 2 < trimmed.size()) {
      int hi = HexDigitValue(trimmed[i + 1]);
      int lo = HexDigitValue(trimmed[i + 2]);
      if (hi >= 0 && lo >= 0) {
        decoded.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
        continue;
      }
    }
    decoded.push_back(trimmed[i]);
  }
  if (decoded.empty())
    return false;
  *out_path = std::move(decoded);
  return true;
}

void CollectClipboardRefPaths(BMessage* data, std::vector<std::string>* out) {
  if (!data || !out)
    return;
  char* name = nullptr;
  type_code type = 0;
  int32 count = 0;
  for (int32 i = 0;
       data->GetInfo(B_REF_TYPE, i, &name, &type, &count) == B_OK; ++i) {
    if (!name)
      continue;
    for (int32 j = 0; j < count; ++j) {
      entry_ref ref;
      if (data->FindRef(name, j, &ref) != B_OK)
        continue;
      BPath path(&ref);
      if (path.InitCheck() != B_OK || !path.Path() || path.Path()[0] == '\0')
        continue;
      std::string p(path.Path());
      if (std::find(out->begin(), out->end(), p) == out->end())
        out->push_back(std::move(p));
    }
  }
}

void AddUriListRefsToClipboard(BMessage* data, const uint8_t* bytes,
                               uint32_t length) {
  if (!data || !bytes || length == 0)
    return;
  // Tracker uses kCopySelectionTo ('Tcsl') paired with "r<dev>_<ino>" refs.
  const int32 kTrackerCopySelectionTo = 'Tcsl';
  std::string text(reinterpret_cast<const char*>(bytes), length);
  size_t pos = 0;
  while (pos < text.size()) {
    size_t nl = text.find('\n', pos);
    std::string line = (nl == std::string::npos)
                           ? text.substr(pos)
                           : text.substr(pos, nl - pos);
    pos = (nl == std::string::npos) ? text.size() : nl + 1;
    std::string path;
    if (!DecodeFileUriLine(line, &path))
      continue;
    BEntry entry(path.c_str(), false);
    entry_ref ref;
    if (entry.InitCheck() != B_OK || entry.GetRef(&ref) != B_OK)
      continue;
    data->AddRef("refs", &ref);
    node_ref node;
    if (entry.GetNodeRef(&node) == B_OK) {
      char ref_name[64];
      char mode_name[64];
      snprintf(ref_name, sizeof(ref_name), "r%" B_PRIdDEV "_%" B_PRIdINO,
               node.device, node.node);
      snprintf(mode_name, sizeof(mode_name), "m%" B_PRIdDEV "_%" B_PRIdINO,
               node.device, node.node);
      if (!data->HasRef(ref_name)) {
        data->AddInt32(mode_name, kTrackerCopySelectionTo);
        data->AddRef(ref_name, &ref);
      }
    }
  }
}

int ClipboardWrite(const hn_data_part* parts, uint32_t part_count,
                   const uint8_t* bitmap_bgra, int32_t bitmap_width,
                   int32_t bitmap_height, int32_t bitmap_stride) {
  if (!ClipboardReady() || !be_clipboard->Lock())
    return 1;
  if (be_clipboard->Clear() != B_OK) {
    be_clipboard->Unlock();
    return 1;
  }
  BMessage* data = be_clipboard->Data();
  int rc = 0;
  if (data && parts) {
    for (uint32_t i = 0; i < part_count; ++i) {
      if (!parts[i].mime)
        continue;
      if (data->AddData(parts[i].mime, B_MIME_TYPE, parts[i].bytes,
                        parts[i].length) != B_OK) {
        rc = 1;
      }
      if (strcmp(parts[i].mime, "text/uri-list") == 0) {
        AddUriListRefsToClipboard(data, parts[i].bytes, parts[i].length);
      }
    }
  }
  if (data && bitmap_bgra && bitmap_width > 0 && bitmap_height > 0 &&
      bitmap_stride >= bitmap_width * 4) {
    BBitmap bitmap(BRect(0, 0, bitmap_width - 1, bitmap_height - 1),
                   B_BITMAP_NO_SERVER_LINK, B_RGBA32);
    if (bitmap.InitCheck() == B_OK &&
        bitmap.ImportBits(bitmap_bgra, bitmap_stride * bitmap_height,
                          bitmap_stride, 0, B_RGBA32) == B_OK) {
      BMessage archive;
      if (bitmap.Archive(&archive) == B_OK)
        data->AddMessage("image/bitmap", &archive);
    }
  }
  if (be_clipboard->Commit() != B_OK)
    rc = 1;
  be_clipboard->Unlock();
  return rc;
}

bool FindClipboardBytes(BMessage* data, const char* mime, const void** bytes,
                        ssize_t* size) {
  if (!data || !mime || !bytes || !size)
    return false;
  if (data->FindData(mime, B_MIME_TYPE, bytes, size) == B_OK && *bytes)
    return true;
  if (strcmp(mime, "text/plain") == 0 &&
      data->FindData(mime, B_STRING_TYPE, bytes, size) == B_OK && *bytes) {
    if (*size > 0 && static_cast<const char*>(*bytes)[*size - 1] == '\0')
      *size -= 1;
    return true;
  }
  return false;
}

int ClipboardRead(const char* mime, uint8_t* out, uint32_t* inout_len) {
  if (!ClipboardReady() || !mime || !be_clipboard->Lock())
    return 2;
  BMessage* data = be_clipboard->Data();
  const void* bytes = nullptr;
  ssize_t size = 0;
  bool found = FindClipboardBytes(data, mime, &bytes, &size);
  int rc = 2;
  if (found && size >= 0) {
    rc = CopyOut(bytes, static_cast<uint32_t>(size), out, inout_len);
  } else if (strcmp(mime, "text/uri-list") == 0) {
    std::vector<std::string> paths;
    CollectClipboardRefPaths(data, &paths);
    if (!paths.empty()) {
      std::string uri_list;
      for (const std::string& p : paths) {
        uri_list += EncodeFileUri(p);
        uri_list += "\r\n";
      }
      rc = CopyOut(uri_list.data(), static_cast<uint32_t>(uri_list.size()),
                   out, inout_len);
    }
  }
  be_clipboard->Unlock();
  return rc;
}

int ClipboardMimes(char* out, uint32_t* inout_len) {
  if (!ClipboardReady() || !be_clipboard->Lock())
    return 2;
  BMessage* data = be_clipboard->Data();
  std::string names;
  if (data) {
    char* name = nullptr;
    type_code type = 0;
    for (int32 i = 0; data->GetInfo(B_ANY_TYPE, i, &name, &type) == B_OK;
         ++i) {
      if (!name || name[0] == '\0')
        continue;
      names.append(name);
      names.push_back('\0');
    }
    if (data->HasMessage("image/bitmap") &&
        names.find(std::string("image/bitmap\0", 13)) == std::string::npos) {
      names.append("image/bitmap");
      names.push_back('\0');
    }
    char* ref_name = nullptr;
    type_code ref_type = 0;
    if (data->GetInfo(B_REF_TYPE, 0, &ref_name, &ref_type) == B_OK &&
        names.find(std::string("text/uri-list\0", 14)) == std::string::npos) {
      names.append("text/uri-list");
      names.push_back('\0');
    }
  }
  int rc = 2;
  if (!names.empty())
    rc = CopyOut(names.data(), static_cast<uint32_t>(names.size()), out,
                 inout_len);
  be_clipboard->Unlock();
  return rc;
}

int ClipboardReadBitmap(uint8_t* out, uint32_t* inout_len, int32_t* width,
                        int32_t* height) {
  if (!ClipboardReady() || !be_clipboard->Lock())
    return 2;
  BMessage archive;
  BMessage* data = be_clipboard->Data();
  int rc = 2;
  if (data && data->FindMessage("image/bitmap", &archive) == B_OK) {
    BBitmap src(&archive);
    if (src.InitCheck() == B_OK) {
      BBitmap dst(src.Bounds(), B_BITMAP_NO_SERVER_LINK, B_RGBA32);
      if (dst.InitCheck() == B_OK && dst.ImportBits(&src) == B_OK) {
        int32_t w = dst.Bounds().IntegerWidth() + 1;
        int32_t h = dst.Bounds().IntegerHeight() + 1;
        int32_t stride = w * 4;
        uint32_t need = static_cast<uint32_t>(stride * h);
        if (width)
          *width = w;
        if (height)
          *height = h;
        if (!out || !inout_len || *inout_len < need) {
          if (inout_len)
            *inout_len = need;
          rc = 1;
        } else {
          const uint8_t* bits = static_cast<const uint8_t*>(dst.Bits());
          int32_t src_stride = dst.BytesPerRow();
          for (int32_t row = 0; row < h; ++row) {
            memcpy(out + static_cast<size_t>(row) * static_cast<size_t>(stride),
                   bits + static_cast<size_t>(row) *
                              static_cast<size_t>(src_stride),
                   static_cast<size_t>(stride));
          }
          *inout_len = need;
          rc = 0;
        }
      }
    }
  }
  be_clipboard->Unlock();
  return rc;
}

int ClipboardIsOwner() {
  if (!ClipboardReady() || !be_clipboard->Lock())
    return 0;
  BMessenger source = be_clipboard->DataSource();
  be_clipboard->Unlock();
  return source.Team() == be_app->Team() ? 1 : 0;
}

uint32_t ClipboardSequence() {
  if (!be_clipboard)
    return 0;
  return be_clipboard->SystemCount();
}

int ClipboardWatch() {
  if (!ClipboardReady())
    return 1;
  return be_clipboard->StartWatching(BMessenger(be_app)) == B_OK ? 0 : 1;
}

int WindowStartDrag(uint32_t id, const hn_drag_offer* offer) {
  if (!offer || offer->struct_size < sizeof(hn_drag_offer))
    return 1;
  HnWindow* window = FindWindow(id);
  if (!window || !window->Lock())
    return 1;
  int rc = window->QueueDataDrag(offer);
  window->Unlock();
  return rc;
}

void WindowCancelDrag(uint32_t id) {
  HnWindow* window = FindWindow(id);
  if (!window)
    return;
  BMessenger(window).SendMessage(kMsgCancelDataDrag);
}

int WindowUpdateDragImage(uint32_t id, int32_t width, int32_t height,
                          int32_t hotspot_x, int32_t hotspot_y,
                          const uint8_t* bgra, int32_t stride_bytes) {
  (void)id;
  (void)width;
  (void)height;
  (void)hotspot_x;
  (void)hotspot_y;
  (void)bgra;
  (void)stride_bytes;
  // HACK(haiku): DragMessage takes the bitmap once, at the start of the
  // session. A later image is not shown.
  return 1;
}

void WindowSetCaret(uint32_t id, int32_t x, int32_t y, int32_t width,
                    int32_t height) {
  WithWindow(id, [=](HnWindow* window) { window->SetCaret(x, y, width, height); });
}

float SystemScale() {
  if (!be_plain_font)
    return 1.0f;
  float size = be_plain_font->Size();
  if (size <= 0.f)
    return 1.0f;
  return size / 12.0f;
}

void SubtractDeskbar(BRect screen, BRect* work) {
  *work = screen;
  BDeskbar deskbar;
  if (!deskbar.IsRunning() || deskbar.IsAutoHide())
    return;
  BRect bar = deskbar.Frame();
  if (!screen.Intersects(bar))
    return;
  BRect overlap = screen & bar;
  float dist_left = overlap.left - screen.left;
  float dist_top = overlap.top - screen.top;
  float dist_right = screen.right - overlap.right;
  float dist_bottom = screen.bottom - overlap.bottom;
  float nearest = dist_left;
  if (dist_right < nearest)
    nearest = dist_right;
  if (dist_top < nearest)
    nearest = dist_top;
  if (dist_bottom < nearest)
    nearest = dist_bottom;
  if (nearest == dist_top && overlap.Width() >= overlap.Height())
    work->top = overlap.bottom + 1;
  else if (nearest == dist_bottom && overlap.Width() >= overlap.Height())
    work->bottom = overlap.top - 1;
  else if (nearest == dist_left)
    work->left = overlap.right + 1;
  else if (nearest == dist_right)
    work->right = overlap.left - 1;
  else if (overlap.Width() >= overlap.Height())
    work->top = overlap.bottom + 1;
  else
    work->left = overlap.right + 1;
  if (!work->IsValid())
    *work = screen;
}

bool ScreenAt(int32_t index, BScreen* screen) {
  if (!screen || index < 0)
    return false;
  if (!screen->IsValid())
    return false;
  for (int32_t i = 0; i < index; ++i) {
    if (screen->SetToNext() != B_OK || !screen->IsValid())
      return false;
  }
  return screen->IsValid();
}

int64_t RefreshOf(BScreen* screen) {
  display_mode mode;
  if (!screen || screen->GetMode(&mode) != B_OK)
    return 0;
  uint32_t pixel_clock = mode.timing.pixel_clock;
  uint32_t h_total = mode.timing.h_total;
  uint32_t v_total = mode.timing.v_total;
  if (pixel_clock == 0 || h_total == 0 || v_total == 0)
    return 0;
  uint64_t interval =
      static_cast<uint64_t>(h_total) * v_total * 1000ull / pixel_clock;
  if (interval < 3333 || interval > 100000)
    return 0;
  return static_cast<int64_t>(interval);
}

int ScreenCount() {
  if (!g_own_app.load())
    return 0;
  int count = 0;
  BScreen screen(B_MAIN_SCREEN_ID);
  while (screen.IsValid()) {
    ++count;
    if (screen.SetToNext() != B_OK)
      break;
  }
  return count;
}

int ScreenGet(int32_t index, hn_screen_info* out) {
  if (!out || out->struct_size < sizeof(hn_screen_info))
    return 1;
  BScreen screen(B_MAIN_SCREEN_ID);
  if (!ScreenAt(index, &screen))
    return 1;
  BRect frame = screen.Frame();
  BRect work;
  SubtractDeskbar(frame, &work);
  out->index = index;
  out->primary = screen.ID().id == B_MAIN_SCREEN_ID.id ? 1 : 0;
  out->x = static_cast<int32_t>(frame.left);
  out->y = static_cast<int32_t>(frame.top);
  out->width = frame.IntegerWidth() + 1;
  out->height = frame.IntegerHeight() + 1;
  out->work_x = static_cast<int32_t>(work.left);
  out->work_y = static_cast<int32_t>(work.top);
  out->work_width = work.IntegerWidth() + 1;
  out->work_height = work.IntegerHeight() + 1;
  out->scale = SystemScale();
  out->refresh_interval_us = RefreshOf(&screen);
  return 0;
}

int ScreenWatch() {
  // B_SCREEN_CHANGED arrives on each HnWindow::ScreenChanged.
  // B_COLORS_UPDATED and B_FONTS_UPDATED arrive on HnApplication.
  return g_own_app.load() ? 0 : 1;
}

int FontSettingsGet(hn_font_settings* out) {
  if (!out || out->struct_size < sizeof(hn_font_settings))
    return -1;
  uint32_t sz = out->struct_size;
  memset(out, 0, sz);
  out->struct_size = sz;
  out->hinting_mode = 1;  // HINTING_MODE_ON
  out->subpixel_aa = 0;   // grayscale fallback
  out->subpixel_rgb = 1;  // RGB fallback
  out->valid = 0;

  if (!be_app)
    return 0;

  if (be_plain_font) {
    font_family family;
    font_style style;
    be_plain_font->GetFamilyAndStyle(&family, &style);
    strlcpy(out->family, family, sizeof(out->family));
    strlcpy(out->style, style, sizeof(out->style));
    out->valid = 1;
  }

  using GetHintingFn = status_t (*)(uint8*);
  using GetSubpixelFn = status_t (*)(bool*);
  using GetOrderingFn = status_t (*)(bool*);
  static GetHintingFn fn_hinting = reinterpret_cast<GetHintingFn>(
      dlsym(RTLD_DEFAULT, "_Z16get_hinting_modePh"));
  static GetSubpixelFn fn_subpixel = reinterpret_cast<GetSubpixelFn>(
      dlsym(RTLD_DEFAULT, "_Z25get_subpixel_antialiasingPb"));
  static GetOrderingFn fn_ordering = reinterpret_cast<GetOrderingFn>(
      dlsym(RTLD_DEFAULT, "_Z32get_is_subpixel_ordering_regularPb"));

  uint8 hinting = 1;
  if (fn_hinting && fn_hinting(&hinting) == B_OK) {
    out->hinting_mode = hinting;
    out->valid = 1;
  }
  bool subpixel = true;
  if (fn_subpixel && fn_subpixel(&subpixel) == B_OK) {
    out->subpixel_aa = subpixel ? 1 : 0;
    out->valid = 1;
  }
  bool regular_rgb = true;
  if (fn_ordering && fn_ordering(&regular_rgb) == B_OK) {
    out->subpixel_rgb = regular_rgb ? 1 : 0;
    out->valid = 1;
  }
  return 0;
}

const hn_window_api kWindowApi = {
    sizeof(hn_window_api),
    HN_WINDOW_API_VERSION,
    &AppStart,
    &AppStop,
    &ScreenRefreshIntervalUs,
    &ScreenFrame,
    &WindowCreate,
    &WindowDestroy,
    &WindowShow,
    &WindowHide,
    &WindowSetTitle,
    &WindowSetBounds,
    &WindowSetNativeFrame,
    &WindowActivate,
    &WindowPresent,
    &WindowSetCapture,
    &WindowSetCursor,
    &WindowSetCursorBitmap,
    &WindowMinimize,
    &WindowMaximize,
    &WindowRestore,
    &WindowSetFullscreen,
    &WindowSetSizeLimits,
    &WindowSetFloating,
    &WindowBeginDrag,
    &WindowMoveCursor,
    &ScreenCursorPosition,
    &KeyRepeatDelayUs,
    &KeyRepeatRate,
    &WindowCreateEx,
    &ClipboardWrite,
    &ClipboardRead,
    &ClipboardMimes,
    &ClipboardReadBitmap,
    &ClipboardIsOwner,
    &ClipboardSequence,
    &ClipboardWatch,
    &WindowStartDrag,
    &WindowCancelDrag,
    &WindowUpdateDragImage,
    &WindowSetCaret,
    &ScreenCount,
    &ScreenGet,
    &ScreenWatch,
    &WindowIsMinimized,
    &FontSettingsGet,
    &WindowIsActive,
};

#define HN_STYLE_EQ(a, b) \
  static_assert(static_cast<int>(a) == static_cast<int>(b), #a)
HN_STYLE_EQ(HN_LOOK_TITLED, B_TITLED_WINDOW_LOOK);
HN_STYLE_EQ(HN_LOOK_NO_BORDER, B_NO_BORDER_WINDOW_LOOK);
HN_STYLE_EQ(HN_FEEL_NORMAL, B_NORMAL_WINDOW_FEEL);
HN_STYLE_EQ(HN_FEEL_MODAL_APP, B_MODAL_APP_WINDOW_FEEL);
HN_STYLE_EQ(HN_FEEL_MODAL_SUBSET, B_MODAL_SUBSET_WINDOW_FEEL);
HN_STYLE_EQ(HN_FEEL_FLOATING_APP, B_FLOATING_APP_WINDOW_FEEL);
HN_STYLE_EQ(HN_FEEL_FLOATING_SUBSET, B_FLOATING_SUBSET_WINDOW_FEEL);
HN_STYLE_EQ(HN_FLAG_NOT_RESIZABLE, B_NOT_RESIZABLE);
HN_STYLE_EQ(HN_FLAG_ACCEPT_FIRST_CLICK, B_WILL_ACCEPT_FIRST_CLICK);
HN_STYLE_EQ(HN_FLAG_NOT_CLOSABLE, B_NOT_CLOSABLE);
HN_STYLE_EQ(HN_FLAG_NOT_ZOOMABLE, B_NOT_ZOOMABLE);
HN_STYLE_EQ(HN_FLAG_AVOID_FRONT, B_AVOID_FRONT);
HN_STYLE_EQ(HN_FLAG_NO_WORKSPACE_ACTIVATION, B_NO_WORKSPACE_ACTIVATION);
HN_STYLE_EQ(HN_FLAG_AVOID_FOCUS, B_AVOID_FOCUS);
HN_STYLE_EQ(HN_FLAG_NOT_MINIMIZABLE, B_NOT_MINIMIZABLE);
#undef HN_STYLE_EQ

const hn_window_api* WindowApi() { return &kWindowApi; }

void Shutdown() {
  // Called from Chromium's AtExitManager, after the browser tore down its
  // Wayland windows. Deleting a BFilePanel this late crashes inside
  // libtracker (it walks be_app's windows while x512's are being destroyed;
  // probe 2026-12-11, docs/notes/stage6-2-design.md), so only stop callbacks
  // here and let process exit take the panel windows down with the team.
  // A BApplication this shim started is quit here if the platform did not
  // already call app_stop. A be_app owned by the Wayland server is not.
  HN_LOG("shutdown (looper %p)", g_looper);
  g_shutting_down.store(true);
  CloseAllAudio();
  AppStop();
}

int RevealInTracker(const char* path) {
  if (!path || path[0] == '\0')
    return 1;
  BEntry entry(path, false);
  if (entry.InitCheck() != B_OK)
    return 1;
  BEntry parent;
  entry_ref parent_ref;
  if (entry.GetParent(&parent) != B_OK || parent.GetRef(&parent_ref) != B_OK)
    return 1;
  BMessage msg(B_REFS_RECEIVED);
  if (msg.AddRef("refs", &parent_ref) != B_OK)
    return 1;
  node_ref child_node;
  if (entry.Exists() && entry.GetNodeRef(&child_node) == B_OK) {
    msg.AddData("nodeRefToSelect", B_RAW_TYPE, &child_node, sizeof(child_node));
  }
  BMessenger tracker("application/x-vnd.Be-TRAK");
  if (!tracker.IsValid())
    return 1;
  return tracker.SendMessage(&msg) == B_OK ? 0 : 1;
}

int IconForPath(const char* path, int32_t size, uint8_t* out_bgra,
                uint32_t* inout_len) {
  if (!path || path[0] == '\0' || size <= 0 || size > 512 || !inout_len)
    return 2;
  BBitmap icon(BRect(0, 0, size - 1, size - 1), B_BITMAP_NO_SERVER_LINK,
               B_RGBA32);
  if (icon.InitCheck() != B_OK || !icon.Bits())
    return 2;
  memset(icon.Bits(), 0, icon.BitsLength());

  icon_size which = static_cast<icon_size>(size);
  bool ok = false;
  BEntry entry(path, true);
  entry_ref ref;
  if (entry.InitCheck() == B_OK && entry.Exists() &&
      entry.GetRef(&ref) == B_OK) {
    ok = (BNodeInfo::GetTrackerIcon(&ref, &icon, which) == B_OK);
  }
  if (!ok) {
    BMimeType mime;
    if (BMimeType::GuessMimeType(path, &mime) == B_OK) {
      ok = (mime.GetIcon(&icon, which) == B_OK);
      if (!ok) {
        BMimeType super;
        if (mime.GetSupertype(&super) == B_OK)
          ok = (super.GetIcon(&icon, which) == B_OK);
      }
    }
    if (!ok) {
      BMimeType generic(B_FILE_MIME_TYPE);
      ok = (generic.GetIcon(&icon, which) == B_OK);
    }
  }
  if (!ok)
    return 2;

  uint32_t row_bytes = static_cast<uint32_t>(size) * 4u;
  uint32_t need = row_bytes * static_cast<uint32_t>(size);
  if (!out_bgra || *inout_len < need) {
    *inout_len = need;
    return 1;
  }
  const uint8_t* bits = static_cast<const uint8_t*>(icon.Bits());
  int32_t src_stride = icon.BytesPerRow();
  for (int32_t row = 0; row < size; ++row) {
    memcpy(out_bgra + static_cast<size_t>(row) * row_bytes,
           bits + static_cast<size_t>(row) * static_cast<size_t>(src_stride),
           row_bytes);
  }
  *inout_len = need;
  return 0;
}

// ---- API v8 (stage 7.1-7.2: Wi-Fi SSID & native system colors) ----

int WifiSsidForInterface(const char* if_name, char* out, size_t out_size) {
  if (if_name == NULL || if_name[0] == '\0' || out == NULL || out_size == 0)
    return 2;
  BNetworkDevice device(if_name);
  if (!device.Exists() || !device.IsWireless())
    return 1;
  uint32 cookie = 0;
  wireless_network net = {};
  if (device.GetNextAssociatedNetwork(cookie, net) != B_OK)
    return 1;
  size_t len = strnlen(net.name, sizeof(net.name));
  if (len == 0)
    return 1;
  if (len + 1 > out_size)
    return 2;
  memcpy(out, net.name, len);
  out[len] = '\0';
  return 0;
}

uint32_t PackRgbColor(rgb_color c) {
  return (static_cast<uint32_t>(c.alpha) << 24) |
         (static_cast<uint32_t>(c.red) << 16) |
         (static_cast<uint32_t>(c.green) << 8) |
         static_cast<uint32_t>(c.blue);
}

int SystemColorsGet(hn_system_colors* out) {
  if (out == NULL || out->struct_size < sizeof(hn_system_colors))
    return 2;
  out->valid = 0;
  if (!AppReady())
    return 1;
  out->panel_background = PackRgbColor(ui_color(B_PANEL_BACKGROUND_COLOR));
  out->panel_text = PackRgbColor(ui_color(B_PANEL_TEXT_COLOR));
  out->document_background = PackRgbColor(ui_color(B_DOCUMENT_BACKGROUND_COLOR));
  out->document_text = PackRgbColor(ui_color(B_DOCUMENT_TEXT_COLOR));
  out->control_background = PackRgbColor(ui_color(B_CONTROL_BACKGROUND_COLOR));
  out->control_text = PackRgbColor(ui_color(B_CONTROL_TEXT_COLOR));
  out->control_highlight = PackRgbColor(ui_color(B_CONTROL_HIGHLIGHT_COLOR));
  out->navigation_base = PackRgbColor(ui_color(B_NAVIGATION_BASE_COLOR));
  out->window_tab = PackRgbColor(ui_color(B_WINDOW_TAB_COLOR));
  out->link_text = PackRgbColor(ui_color(B_LINK_TEXT_COLOR));
  out->scroll_bar_thumb = PackRgbColor(ui_color(B_SCROLL_BAR_THUMB_COLOR));
  out->valid = 1;
  return 0;
}


// --- Version 10: Native Haiku Printing via BPrintJob ---

}  // namespace

struct hn_print_job {
  BPrintJob* job;
  bool began;
};

namespace {

constexpr const char* kPrintServerSignature = "application/x-vnd.Be-PSRV";
constexpr uint32 kPsrvGetActivePrinter = 'pgcp';
constexpr uint32 kPsrvGetDefaultSettings = 'pdef';
constexpr bigtime_t kPrintServerTimeoutUs = 500000;  // 500 ms

void CopyCString(char* dst, size_t cap, const char* src) {
  if (dst == NULL || cap == 0)
    return;
  if (src == NULL) {
    dst[0] = '\0';
    return;
  }
  size_t len = strlen(src);
  if (len >= cap)
    len = cap - 1;
  memcpy(dst, src, len);
  dst[len] = '\0';
}

bool ReadStringAttr(BNode& node, const char* attr, char* out, size_t cap) {
  if (out == NULL || cap == 0)
    return false;
  out[0] = '\0';
  ssize_t n = node.ReadAttr(attr, B_STRING_TYPE, 0, out, cap - 1);
  if (n <= 0)
    return false;
  out[n] = '\0';
  return out[0] != '\0';
}

bool QueryActivePrinterName(char* out, size_t cap) {
  if (out == NULL || cap == 0)
    return false;
  out[0] = '\0';
  BMessenger psrv(kPrintServerSignature);
  if (!psrv.IsValid())
    return false;
  BMessage req(kPsrvGetActivePrinter);
  BMessage reply;
  if (psrv.SendMessage(&req, &reply, kPrintServerTimeoutUs,
                       kPrintServerTimeoutUs) != B_OK) {
    return false;
  }
  const char* name = NULL;
  if (reply.FindString("printer_name", &name) != B_OK || name == NULL ||
      name[0] == '\0') {
    return false;
  }
  CopyCString(out, cap, name);
  return true;
}

void FillDefaultPrintSettings(hn_print_settings* out,
                              const char* printer_name) {
  memset(out, 0, sizeof(*out));
  CopyCString(out->printer_name, sizeof(out->printer_name), printer_name);
  // Default US Letter at 72 pt/in with 0.25" margins, 300 DPI.
  out->paper_width_pt = 612;
  out->paper_height_pt = 792;
  out->printable_x_pt = 18;
  out->printable_y_pt = 18;
  out->printable_width_pt = 576;
  out->printable_height_pt = 756;
  out->x_dpi = 300;
  out->y_dpi = 300;
  out->first_page = 1;
  out->last_page = INT32_MAX;
  out->color = 1;
}

void FillSettingsFromBPrintJob(BPrintJob* job,
                               hn_print_settings* out,
                               const char* printer_name) {
  FillDefaultPrintSettings(out, printer_name);
  if (job == NULL)
    return;
  BRect paper = job->PaperRect();
  BRect printable = job->PrintableRect();
  if (paper.IsValid() && paper.Width() > 0 && paper.Height() > 0) {
    out->paper_width_pt = static_cast<int32_t>(paper.Width() + 1.0f);
    out->paper_height_pt = static_cast<int32_t>(paper.Height() + 1.0f);
  }
  if (printable.IsValid() && printable.Width() > 0 && printable.Height() > 0) {
    out->printable_x_pt = static_cast<int32_t>(printable.left);
    out->printable_y_pt = static_cast<int32_t>(printable.top);
    out->printable_width_pt = static_cast<int32_t>(printable.Width() + 1.0f);
    out->printable_height_pt = static_cast<int32_t>(printable.Height() + 1.0f);
  }
  int32 xdpi = 0, ydpi = 0;
  job->GetResolution(&xdpi, &ydpi);
  if (xdpi > 0)
    out->x_dpi = xdpi;
  if (ydpi > 0)
    out->y_dpi = ydpi;
  int32 first = job->FirstPage();
  int32 last = job->LastPage();
  if (first >= 1)
    out->first_page = first;
  if (last >= first && last > 0)
    out->last_page = last;
  out->color = (job->PrinterType() == BPrintJob::B_BW_PRINTER) ? 0 : 1;
}

int32_t PrintListPrinters(hn_printer_info* out,
                          int32_t max_count,
                          char* default_out,
                          int32_t default_cap) {
  if (default_out != NULL && default_cap > 0)
    default_out[0] = '\0';

  char active_printer[128];
  active_printer[0] = '\0';
  QueryActivePrinterName(active_printer, sizeof(active_printer));
  if (default_out != NULL && default_cap > 0)
    CopyCString(default_out, static_cast<size_t>(default_cap), active_printer);

  BPath printers_path;
  if (find_directory(B_USER_SETTINGS_DIRECTORY, &printers_path) != B_OK)
    return 0;
  printers_path.Append("printers");

  BDirectory dir(printers_path.Path());
  if (dir.InitCheck() != B_OK)
    return 0;

  int32_t count = 0;
  BEntry entry;
  while (dir.GetNextEntry(&entry) == B_OK) {
    if (!entry.IsDirectory())
      continue;

    char entry_name[B_FILE_NAME_LENGTH];
    if (entry.GetName(entry_name) != B_OK)
      continue;

    BNode node(&entry);
    if (node.InitCheck() != B_OK)
      continue;

    char mime[128];
    char pname[128];
    bool has_mime = ReadStringAttr(node, "BEOS:TYPE", mime, sizeof(mime));
    bool has_name = ReadStringAttr(node, "Printer Name", pname, sizeof(pname));
    if (!has_name && (!has_mime || strstr(mime, "printer") == NULL)) {
      continue;
    }
    if (!has_name)
      CopyCString(pname, sizeof(pname), entry_name);

    char driver[128];
    ReadStringAttr(node, "Driver Name", driver, sizeof(driver));
    char transport[64];
    ReadStringAttr(node, "transport", transport, sizeof(transport));
    char connection[64];
    ReadStringAttr(node, "connection", connection, sizeof(connection));
    char state_str[64];
    ReadStringAttr(node, "state", state_str, sizeof(state_str));

    if (out != NULL && count < max_count) {
      hn_printer_info* dst = &out[count];
      memset(dst, 0, sizeof(*dst));
      CopyCString(dst->name, sizeof(dst->name), pname);
      CopyCString(dst->driver, sizeof(dst->driver), driver);
      if (driver[0] != '\0' && connection[0] != '\0') {
        snprintf(dst->description, sizeof(dst->description), "%s (%s)", driver,
                 connection);
      } else if (driver[0] != '\0') {
        CopyCString(dst->description, sizeof(dst->description), driver);
      } else if (transport[0] != '\0') {
        CopyCString(dst->description, sizeof(dst->description), transport);
      }
      dst->is_default =
          (active_printer[0] != '\0' && strcmp(pname, active_printer) == 0) ? 1
                                                                            : 0;
      dst->state =
          (state_str[0] != '\0' && strcasecmp(state_str, "free") != 0 &&
           strcasecmp(state_str, "idle") != 0)
              ? 1
              : 0;
    }
    count++;
  }

  return count;
}

hn_print_job* PrintJobCreate(const char* job_name) {
  hn_print_job* handle = new (std::nothrow) hn_print_job();
  if (handle == NULL)
    return NULL;
  handle->job = new (std::nothrow) BPrintJob(
      (job_name != NULL && job_name[0] != '\0') ? job_name : "Chromium");
  handle->began = false;
  if (handle->job == NULL) {
    delete handle;
    return NULL;
  }
  return handle;
}

int32_t PrintJobConfig(hn_print_job* handle,
                       int32_t show_dialog,
                       hn_print_settings* out_settings) {
  if (handle == NULL || handle->job == NULL || out_settings == NULL)
    return -2;

  char active_printer[128];
  active_printer[0] = '\0';
  int32_t printer_count =
      PrintListPrinters(NULL, 0, active_printer, sizeof(active_printer));
  FillDefaultPrintSettings(out_settings, active_printer);

  if (printer_count <= 0)
    return -2;

  BMessenger psrv(kPrintServerSignature);
  if (!psrv.IsValid())
    return -2;

  if (!show_dialog) {
    BMessage req(kPsrvGetDefaultSettings);
    BMessage reply;
    if (psrv.SendMessage(&req, &reply, kPrintServerTimeoutUs,
                         kPrintServerTimeoutUs) == B_OK) {
      BRect paper, printable;
      if (reply.FindRect("paper_rect", &paper) == B_OK && paper.IsValid() &&
          paper.Width() > 0 && paper.Height() > 0) {
        out_settings->paper_width_pt = static_cast<int32_t>(paper.Width() + 1.0f);
        out_settings->paper_height_pt =
            static_cast<int32_t>(paper.Height() + 1.0f);
      }
      if (reply.FindRect("printable_rect", &printable) == B_OK &&
          printable.IsValid() && printable.Width() > 0 &&
          printable.Height() > 0) {
        out_settings->printable_x_pt = static_cast<int32_t>(printable.left);
        out_settings->printable_y_pt = static_cast<int32_t>(printable.top);
        out_settings->printable_width_pt =
            static_cast<int32_t>(printable.Width() + 1.0f);
        out_settings->printable_height_pt =
            static_cast<int32_t>(printable.Height() + 1.0f);
      }
      int64 xres = 0, yres = 0;
      if (reply.FindInt64("xres", &xres) == B_OK && xres > 0)
        out_settings->x_dpi = static_cast<int32_t>(xres);
      if (reply.FindInt64("yres", &yres) == B_OK && yres > 0)
        out_settings->y_dpi = static_cast<int32_t>(yres);
      BMessage* copy = new (std::nothrow) BMessage(reply);
      if (copy != NULL)
        handle->job->SetSettings(copy);
    }
    return 0;
  }

  if (!AppReady())
    return -2;

  status_t st = handle->job->ConfigPage();
  if (st != B_OK)
    return -1;

  st = handle->job->ConfigJob();
  if (st != B_OK)
    return -1;

  QueryActivePrinterName(active_printer, sizeof(active_printer));
  FillSettingsFromBPrintJob(handle->job, out_settings, active_printer);
  return 0;
}

int32_t PrintJobBegin(hn_print_job* handle) {
  if (handle == NULL || handle->job == NULL)
    return -2;
  if (!AppReady())
    return -2;
  BMessenger psrv(kPrintServerSignature);
  if (!psrv.IsValid())
    return -2;
  char active[128];
  if (PrintListPrinters(NULL, 0, active, sizeof(active)) <= 0)
    return -2;

  handle->job->BeginJob();
  if (!handle->job->CanContinue())
    return -1;
  handle->began = true;
  return 0;
}

int32_t PrintJobSpoolPageBgra(hn_print_job* handle,
                              const uint8_t* bgra,
                              int32_t width,
                              int32_t height,
                              int32_t stride) {
  if (handle == NULL || handle->job == NULL || !handle->began || bgra == NULL ||
      width <= 0 || height <= 0 || stride < width * 4) {
    return -1;
  }
  if (!handle->job->CanContinue())
    return -1;

  BRect page_bounds(0, 0, static_cast<float>(width - 1),
                    static_cast<float>(height - 1));
  BBitmap src_bitmap(page_bounds, B_RGBA32);
  if (src_bitmap.InitCheck() != B_OK)
    return -1;

  uint8_t* dst = static_cast<uint8_t*>(src_bitmap.Bits());
  int32_t dst_bpr = src_bitmap.BytesPerRow();
  int32_t copy_bytes = width * 4;
  for (int32_t y = 0; y < height; ++y) {
    memcpy(dst + y * dst_bpr, bgra + y * stride, static_cast<size_t>(copy_bytes));
  }

  BRect printable = handle->job->PrintableRect();
  BRect target_bounds =
      (printable.IsValid() && printable.Width() > 0 && printable.Height() > 0)
          ? BRect(0, 0, printable.Width(), printable.Height())
          : page_bounds;

  BBitmap canvas(target_bounds, B_RGBA32, true);
  if (canvas.InitCheck() != B_OK)
    return -1;

  BView* view = new BView(target_bounds, "chromium_print_page",
                          B_FOLLOW_NONE, B_WILL_DRAW);
  canvas.AddChild(view);
  if (!canvas.Lock())
    return -1;

  view->SetHighColor(255, 255, 255, 255);
  view->FillRect(target_bounds);
  view->DrawBitmap(&src_bitmap, page_bounds, target_bounds);
  view->Sync();
  handle->job->DrawView(view, target_bounds, BPoint(0, 0));
  canvas.Unlock();

  handle->job->SpoolPage();
  return handle->job->CanContinue() ? 0 : -1;
}

int32_t PrintJobCommit(hn_print_job* handle) {
  if (handle == NULL || handle->job == NULL || !handle->began)
    return -1;
  handle->job->CommitJob();
  handle->began = false;
  return 0;
}

void PrintJobCancel(hn_print_job* handle) {
  if (handle == NULL || handle->job == NULL)
    return;
  handle->job->CancelJob();
  handle->began = false;
}

void PrintJobDestroy(hn_print_job* handle) {
  if (handle == NULL)
    return;
  delete handle->job;
  delete handle;
}

// ---- open URL / MIME (API v13, stage 10) ----

std::mutex g_open_mutex;
hn_open_url_fn g_open_fn = NULL;
void* g_open_ctx = NULL;
std::vector<std::string> g_open_queue;
std::atomic<bool> g_open_filter_installed{false};

void DeliverOpenUrl(const char* url) {
  if (url == NULL || url[0] == '\0')
    return;
  hn_open_url_fn fn = NULL;
  void* ctx = NULL;
  {
    std::lock_guard<std::mutex> lock(g_open_mutex);
    fn = g_open_fn;
    ctx = g_open_ctx;
    if (fn == NULL) {
      g_open_queue.push_back(url);
      return;
    }
  }
  fn(ctx, url);
}

void DeliverRef(const entry_ref& ref) {
  BEntry entry(&ref, true);
  BPath path;
  if (entry.GetPath(&path) != B_OK)
    return;
  const char* leaf = path.Path();
  if (leaf == NULL)
    return;
  if (strncmp(leaf, "http://", 7) == 0 || strncmp(leaf, "https://", 8) == 0 ||
      strncmp(leaf, "file://", 7) == 0) {
    DeliverOpenUrl(leaf);
    return;
  }
  BNode node(&ref);
  BString url;
  if (node.InitCheck() == B_OK &&
      node.ReadAttrString("META:URL", &url) == B_OK && url.Length() > 0) {
    DeliverOpenUrl(url.String());
    return;
  }
  std::string file_url = std::string("file://") + path.Path();
  DeliverOpenUrl(file_url.c_str());
}

void HandleRefsMessage(BMessage* message) {
  if (message == NULL)
    return;
  entry_ref ref;
  for (int32 i = 0; message->FindRef("refs", i, &ref) == B_OK; i++)
    DeliverRef(ref);
}

void HandleArgv(int32 argc, char** argv) {
  for (int32 i = 1; i < argc; i++) {
    if (argv[i] == NULL || argv[i][0] == '-' || argv[i][0] == '\0')
      continue;
    if (strncmp(argv[i], "http://", 7) == 0 || strncmp(argv[i], "https://", 8) == 0 ||
        strncmp(argv[i], "file://", 7) == 0) {
      DeliverOpenUrl(argv[i]);
      continue;
    }
    if (argv[i][0] == '/') {
      std::string file_url = std::string("file://") + argv[i];
      DeliverOpenUrl(file_url.c_str());
      continue;
    }
    DeliverOpenUrl(argv[i]);
  }
}

filter_result OpenFilter(BMessage* msg, BHandler**, BMessageFilter*) {
  if (msg == NULL)
    return B_DISPATCH_MESSAGE;
  if (msg->what == B_REFS_RECEIVED) {
    HandleRefsMessage(msg);
    return B_SKIP_MESSAGE;
  }
  return B_DISPATCH_MESSAGE;
}

bool EnsureOpenFilter() {
  if (g_open_filter_installed.load())
    return true;
  if (be_app == NULL || be_app->LockWithTimeout(1000000) != B_OK)
    return false;
  if (!g_open_filter_installed.load()) {
    be_app->AddCommonFilter(new BMessageFilter(B_REFS_RECEIVED, OpenFilter));
    g_open_filter_installed.store(true);
  }
  be_app->Unlock();
  return true;
}

void OpenSetHandler(hn_open_url_fn fn, void* ctx) {
  std::vector<std::string> pending;
  {
    std::lock_guard<std::mutex> lock(g_open_mutex);
    g_open_fn = fn;
    g_open_ctx = ctx;
    if (fn != NULL)
      pending.swap(g_open_queue);
    else
      g_open_queue.clear();
  }
  EnsureOpenFilter();
  if (fn == NULL)
    return;
  for (const std::string& url : pending)
    fn(ctx, url.c_str());
}

int MimePreferredApp(const char* mime, char* out, size_t out_len) {
  if (mime == NULL || out == NULL || out_len == 0)
    return -1;
  BMimeType type(mime);
  if (type.InitCheck() != B_OK)
    return -1;
  char signature[B_MIME_TYPE_LENGTH];
  if (type.GetPreferredApp(signature) != B_OK)
    return -1;
  if (strlcpy(out, signature, out_len) >= out_len)
    return -1;
  return 0;
}

int MimeSetPreferredApp(const char* mime, const char* signature) {
  if (mime == NULL || signature == NULL)
    return -1;
  BMimeType type(mime);
  if (type.InitCheck() != B_OK)
    return -1;
  return type.SetPreferredApp(signature) == B_OK ? 0 : -1;
}

void HnApplication::ReadyToRun() {
  fArgvSeen = true;
  BApplication::ReadyToRun();
}

void HnApplication::RefsReceived(BMessage* message) {
  HandleRefsMessage(message);
}

void HnApplication::ArgvReceived(int32 argc, char** argv) {
  // Tracker and `open` put a URL on argv. The first delivery is the launch
  // that started this process; Chromium's own command line already opens it.
  // A later delivery is a second launch of this B_SINGLE_LAUNCH app.
  if (!fArgvSeen) {
    fArgvSeen = true;
    return;
  }
  HandleArgv(argc, argv);
}

const hn_api kApi = {
  sizeof(hn_api),
  HN_API_VERSION,
  &AppReady,
  &FilePanelShow,
  &FilePanelCancel,
  &Shutdown,
  &KeystoreGetOrAdd,
  &NotifyShow,
  &NotifyClose,
  &NotifySetClickHandler,
  &AudioQuery,
  &AudioOpen,
  &AudioStart,
  &AudioStop,
  &AudioSetVolume,
  &AudioClose,
  &AudioRefreshLatency,
  &AudioFillCount,
  &AudioServerId,
  &WindowApi,
  &RevealInTracker,
  &IconForPath,
  &WifiSsidForInterface,
  &SystemColorsGet,
  &AudioListDevices,
  &AudioOpenDevice,
  &AudioQueryInput,
  &AudioInputOpen,
  &AudioInputStart,
  &AudioInputStop,
  &AudioInputClose,
  &AudioWatchChanges,
  &ScreenCapture,
  &ScreenCaptureFree,
  &PrintListPrinters,
  &PrintJobCreate,
  &PrintJobConfig,
  &PrintJobBegin,
  &PrintJobSpoolPageBgra,
  &PrintJobCommit,
  &PrintJobCancel,
  &PrintJobDestroy,
  &AudioTakeGlitch,
  &OpenSetHandler,
  &MimePreferredApp,
  &MimeSetPreferredApp,
};

}  // namespace

extern "C" __attribute__((visibility("default"))) const hn_api*
haiku_native_get_api(uint32_t requested_version) {
  if (requested_version > HN_API_VERSION)
    return NULL;
  return &kApi;
}
