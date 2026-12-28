// chromium-notification-click TEAM MESSAGE_ID [URL]
//
// notification_server (NotificationView::MouseDown) starts the click application
// of a notification with be_roster->Launch(signature, {B_REFS_RECEIVED,
// B_ARGV_RECEIVED}); the arguments set with BNotification::AddOnClickArg()
// arrive as ArgvReceived(argc, argv) with argv[0] = this file's path.
//
// If the browser team is still running, the helper sends 'HNcl' {id} to that
// team's be_app. If the team is gone (browser restarted or not running), the
// helper launches Chromium with the stored origin URL so the click is not lost.
#include <Application.h>
#include <Entry.h>
#include <Message.h>
#include <Messenger.h>
#include <MessageRunner.h>
#include <OS.h>
#include <Path.h>
#include <Roster.h>
#include <image.h>

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace {

const uint32 kClickWhat = 'HNcl';

bool SelfDir(char* out, size_t size) {
  image_info info;
  int32 cookie = 0;
  while (get_next_image_info(B_CURRENT_TEAM, &cookie, &info) == B_OK) {
    if (info.type == B_APP_IMAGE) {
      char resolved[PATH_MAX];
      const char* path = realpath(info.name, resolved) ? resolved : info.name;
      if (strlcpy(out, path, size) >= size)
        return false;
      char* slash = strrchr(out, '/');
      if (slash == NULL)
        return false;
      *slash = '\0';
      return true;
    }
  }
  return false;
}

bool FindChromium(char* out, size_t size) {
  char dir[PATH_MAX];
  if (SelfDir(dir, sizeof(dir))) {
    if ((size_t)snprintf(out, size, "%s/Chromium", dir) < size &&
        access(out, X_OK) == 0)
      return true;
  }
  const char* fallbacks[] = {
      "/boot/system/apps/Chromium/Chromium",
      "/boot/home/chr/Chromium",
  };
  for (const char* path : fallbacks) {
    if (access(path, X_OK) == 0)
      return strlcpy(out, path, size) < size;
  }
  return false;
}

void LaunchChromium(const char* url) {
  char chromium[PATH_MAX];
  if (!FindChromium(chromium, sizeof(chromium))) {
    fprintf(stderr, "chromium-notification-click: Chromium binary not found\n");
    return;
  }
  entry_ref ref;
  if (get_ref_for_path(chromium, &ref) == B_OK) {
    if (url != NULL && url[0] != '\0') {
      const char* args[] = {url};
      if (be_roster->Launch(&ref, 1, args) == B_OK)
        return;
    } else if (be_roster->Launch(&ref) == B_OK) {
      return;
    }
  }
  pid_t pid = fork();
  if (pid == 0) {
    if (url != NULL && url[0] != '\0')
      execl(chromium, chromium, url, (char*)NULL);
    else
      execl(chromium, chromium, (char*)NULL);
    _exit(127);
  }
}

class ClickApp : public BApplication {
 public:
  ClickApp() : BApplication("application/x-vnd.Chromium-NotificationClick") {}

  void ArgvReceived(int32 argc, char** argv) override {
    Forward(argc, argv);
    PostMessage(B_QUIT_REQUESTED);
  }

  void ReadyToRun() override {
    BMessage quit(B_QUIT_REQUESTED);
    fQuitRunner = new BMessageRunner(be_app_messenger, &quit, 5000000, 1);
  }

 private:
  void Forward(int32 argc, char** argv) {
    if (argc < 3) {
      fprintf(stderr,
              "usage: chromium-notification-click TEAM MESSAGE_ID [URL]\n");
      return;
    }
    const char* url = (argc >= 4) ? argv[3] : "";
    char* end = NULL;
    const long team = strtol(argv[1], &end, 10);
    if (end == argv[1] || *end != '\0' || team <= 0) {
      fprintf(stderr, "bad team id \"%s\"\n", argv[1]);
      LaunchChromium(url);
      return;
    }
    BMessenger target(NULL, (team_id)team);
    if (!target.IsValid()) {
      LaunchChromium(url);
      return;
    }
    BMessage click(kClickWhat);
    click.AddString("id", argv[2]);
    const status_t r = target.SendMessage(&click, (BHandler*)NULL, 2000000);
    if (r != B_OK) {
      LaunchChromium(url);
      return;
    }
    be_roster->ActivateApp((team_id)team);
  }

  BMessageRunner* fQuitRunner = NULL;
};

}  // namespace

int main() {
  ClickApp app;
  app.Run();
  return 0;
}
