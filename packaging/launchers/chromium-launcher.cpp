// Chromium launchers for Haiku: small B_ARGV_ONLY programs that start the chrome binary lying next to them
// with --ozone-platform=haiku (native BeAPI windows) or --ozone-platform=wayland (bundled Wayland server),
// and pass on every argument and file they were given. Built twice from this file:
//   hclang++ -DCHROMIUM_OZONE_PLATFORM=\"haiku\" ...    -> "Chromium (Native)"
//   hclang++ -DCHROMIUM_OZONE_PLATFORM=\"wayland\" ...  -> "Chromium (Wayland)"
// The chrome directory is found from this program's own image path, so the folder can be moved or renamed,
// and a Deskbar/Desktop symlink to the launcher works too. No shell, so no Terminal window opens.
#include <image.h>

#include <errno.h>

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef CHROMIUM_OZONE_PLATFORM
#error "define CHROMIUM_OZONE_PLATFORM to haiku or wayland"
#endif

static bool self_path(char* out, size_t size) {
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

int main(int argc, char** argv) {
  char self[PATH_MAX];
  if (!self_path(self, sizeof(self))) {
    fprintf(stderr, "Chromium launcher: cannot find my own path\n");
    return 1;
  }
  char* slash = strrchr(self, '/');
  if (slash == NULL) return 1;
  *slash = '\0';
  char chrome[PATH_MAX];
  if ((size_t)snprintf(chrome, sizeof(chrome), "%s/chrome", self) >= sizeof(chrome)) return 1;

  char** args = (char**)calloc(argc + 2, sizeof(char*));
  if (args == NULL) return 1;
  args[0] = chrome;
  args[1] = (char*)"--ozone-platform=" CHROMIUM_OZONE_PLATFORM;
  for (int i = 1; i < argc; i++) args[i + 1] = argv[i];
  args[argc + 1] = NULL;
  execv(chrome, args);
  fprintf(stderr, "Chromium launcher: cannot start %s: %s\n", chrome, strerror(errno));
  return 1;
}
