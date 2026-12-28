// Desktop / web-app shortcut launcher. Reads CHROMIUM:URL (and optional
// CHROMIUM:APPMODE=1 for --app) from its own BFS attributes and starts the
// Chromium binary next to the installed browser.
#include <Application.h>
#include <Entry.h>
#include <Node.h>
#include <Path.h>
#include <image.h>

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace {

bool ReadAttr(const char* path, const char* attr, char* out, size_t out_len) {
  BNode node(path);
  if (node.InitCheck() != B_OK) {
    return false;
  }
  ssize_t n = node.ReadAttr(attr, B_STRING_TYPE, 0, out, out_len - 1);
  if (n <= 0) {
    return false;
  }
  out[n] = '\0';
  return true;
}

bool SelfPath(char* out, size_t size) {
  image_info info;
  int32 cookie = 0;
  while (get_next_image_info(B_CURRENT_TEAM, &cookie, &info) == B_OK) {
    if (info.type == B_APP_IMAGE) {
      char resolved[PATH_MAX];
      const char* path = realpath(info.name, resolved) ? resolved : info.name;
      return strlcpy(out, path, size) < size;
    }
  }
  return false;
}

bool FindChromium(char* out, size_t size) {
  const char* candidates[] = {
      "/boot/home/chr/Chromium",
      "/boot/system/apps/Chromium/Chromium",
      "/boot/system/non-packaged/apps/Chromium/Chromium",
  };
  for (const char* c : candidates) {
    if (access(c, X_OK) == 0) {
      return strlcpy(out, c, size) < size;
    }
  }
  return false;
}

}  // namespace

int main() {
  char self[PATH_MAX];
  if (!SelfPath(self, sizeof(self))) {
    fprintf(stderr, "chromium-webapp-launch: cannot find own path\n");
    return 1;
  }
  char url[2048];
  if (!ReadAttr(self, "CHROMIUM:URL", url, sizeof(url))) {
    fprintf(stderr, "chromium-webapp-launch: missing CHROMIUM:URL\n");
    return 1;
  }
  char mode[8] = "0";
  ReadAttr(self, "CHROMIUM:APPMODE", mode, sizeof(mode));

  char chromium[PATH_MAX];
  if (!FindChromium(chromium, sizeof(chromium))) {
    fprintf(stderr, "chromium-webapp-launch: Chromium binary not found\n");
    return 1;
  }

  if (mode[0] == '1') {
    char app[2100];
    snprintf(app, sizeof(app), "--app=%s", url);
    execl(chromium, chromium, "--ozone-platform=haiku", app, (char*)NULL);
  } else {
    execl(chromium, chromium, "--ozone-platform=haiku", url, (char*)NULL);
  }
  perror("chromium-webapp-launch");
  return 1;
}
