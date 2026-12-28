// chromium-notification-click TEAM MESSAGE_ID (stage 6.2b-2).
//
// notification_server (NotificationView::MouseDown) starts the click application of a notification with
// be_roster->Launch(signature, {B_REFS_RECEIVED, B_ARGV_RECEIVED}); the arguments set with
// BNotification::AddOnClickArg() arrive as ArgvReceived(argc, argv) with argv[0] = this file's path.
// libchromium_haiku_native.so sets TEAM = the browser's team id and MESSAGE_ID = the id it gave the
// notification. This helper sends 'HNcl' {id} to that team's be_app (a message filter of the shim receives it),
// brings the browser to the front and quits. No ProcessSingleton and no command line: it works with any
// number of browser processes and profiles, because the team id selects the process and the message id
// contains the profile.
#include <Application.h>
#include <Message.h>
#include <Messenger.h>
#include <MessageRunner.h>
#include <OS.h>
#include <Roster.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

const uint32 kClickWhat = 'HNcl';

class ClickApp : public BApplication {
 public:
  ClickApp() : BApplication("application/x-vnd.Chromium-NotificationClick") {}

  void ArgvReceived(int32 argc, char** argv) override {
    Forward(argc, argv);
    PostMessage(B_QUIT_REQUESTED);
  }

  // Safety net if no B_ARGV_RECEIVED ever comes (started by hand).
  void ReadyToRun() override {
    BMessage quit(B_QUIT_REQUESTED);
    fQuitRunner = new BMessageRunner(be_app_messenger, &quit, 5000000, 1);
  }

 private:
  void Forward(int32 argc, char** argv) {
    if (argc < 3) {
      fprintf(stderr, "usage: chromium-notification-click TEAM MESSAGE_ID\n");
      return;
    }
    char* end = NULL;
    const long team = strtol(argv[1], &end, 10);
    if (end == argv[1] || *end != '\0' || team <= 0) {
      fprintf(stderr, "bad team id \"%s\"\n", argv[1]);
      return;
    }
    BMessenger target(NULL, (team_id)team);
    if (!target.IsValid()) {
      fprintf(stderr, "browser team %ld is gone\n", team);
      return;
    }
    BMessage click(kClickWhat);
    click.AddString("id", argv[2]);
    const status_t r = target.SendMessage(&click, (BHandler*)NULL, 2000000);
    if (r != B_OK) {
      fprintf(stderr, "send to team %ld: %s\n", team, strerror(r));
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
