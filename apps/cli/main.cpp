// anyandroid — command-line front end of the prototype.
//
//   anyandroid inspect <apk>   static analysis, never executes code
//   anyandroid run <apk>       launches the main activity in a window
//   anyandroid exec <apk|dex> <classe>   runs a console program (main)
//   anyandroid compat          prints the API compatibility matrix

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <fcntl.h>
#include <io.h>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "apk-inspector/apk.h"
#include "bionic/bionic.h"
#include "common/clock.h"
#include "common/bytes.h"
#include "common/file_io.h"
#include "common/log.h"
#include "common/text.h"
#include "common/user_settings.h"
#include "compat/compat.h"
#include "compat/gaps.h"
#include "dex-engine/opcodes.h"
#include "dex-engine/runtime.h"
#include "elf/elf_loader.h"
#include "elf/elf_tls.h"
#ifdef AA_HAVE_ARM64
#include "arm64/arm64.h"
#endif
#include "framework-bridge/audio_flinger.h"
#include "framework-bridge/bridge.h"
#include "framework-bridge/host_hello.h"
#include "headless/headless_backend.h"
#include "headless/input_script.h"
#include "image/aosp.h"
#include "image/apex_cache.h"
#include "image/filesystem.h"
#include "resources/asset_manager.h"
#include "vfs/vfs.h"
#include "lifecycle/app_host.h"
#include "miniz.h"
#include "windows/windowing/frame_window.h"
#include "windows/windowing/win32_backend.h"

#include <windows.h>

namespace fs = std::filesystem;
using namespace aa;

namespace {

// Exit codes (documented in README and `anyandroid help`).
constexpr int kOk = 0;
constexpr int kAppError = 1;     // the app crashed or the program failed
constexpr int kUsage = 2;        // bad command line or unreadable input
constexpr int kNotImplemented = 3;
constexpr int kRefused = 4;      // incompatible APK, launch refused
constexpr int kDeclined = 5;     // the user did not confirm the launch

void out(const std::string& s) {
  aa::log::write_standard(1, s);
}

void err(const std::string& s) {
  std::string line = "anyandroid : " + s + "\n";
  aa::log::write_standard(2, line);
}

void usage() {
  out(
      "AnyAndroid for Windows " AA_VERSION " — prototype de recherche\n"
      "Exécute des applications Android (DEX) comme des processus Windows, sans machine virtuelle.\n"
      "\n"
      "Commandes :\n"
      "  inspect <fichier.apk> [--json] [--all-apis] [--manifest] [--classes] [--disasm <classe|all>]\n"
      "      Analyse statique : manifeste, DEX, bibliothèques natives, API utilisées, verdict.\n"
      "      Aucun code de l'APK n'est exécuté.\n"
      "  native load <fichier.apk|fichier.so>... [--lib <nom.so>[,...]] [--call <symbole>]\n"
      "      Charge chaque bibliothèque x86_64 (lib/x86_64 d'un APK, ou les .so donnés) comme dlopen sur\n"
      "      les shims bionic, initialiseurs compris, et rapporte le résultat ou l'erreur de bionic.\n"
      "      Exécute le code des initialiseurs ; --call appelle une fonction int(void) de la première.\n"
      "  run <fichier.apk> [--yes] [--force] [--activity <classe>] [--headless] [--script <fichier>]\n"
      "                    [--do \"<commandes>\"] [--max-instructions <n>] [--locale <bcp47>]\n"
      "      Lance l'activité principale dans une fenêtre Windows (ou sans fenêtre avec --headless).\n"
      "      Une confirmation est demandée avant d'exécuter le code d'un APK (sauf --yes).\n"
      "      Les ressources (resources.arsc) suivent la langue de Windows, ou --locale.\n"
      "  exec [--bootclasspath <dossier>] <fichier.apk|.dex> <classe> [arguments...]\n"
      "      Exécute la méthode statique main(String[]) d'une classe (programme console).\n"
      "      --bootclasspath : utilise la libcore d'AOSP extraite par `image bootclasspath` (G2) ;\n"
      "      --host-dex <fichier> : code d'hôte d'AnyAndroid (services système, ADR-006) ; par défaut\n"
      "        anyandroid-host.dex à côté de l'exécutable s'il existe ;\n"
      "      --libcore-only : n'en garde que les modules ART et i18n (sans framework.jar).\n"
      "      --system-image <system.img> : sert /system et /apex depuis l'image (ADR-005) ;\n"
      "      chaque android:process de l'application est un processus Windows, comme sur un téléphone\n"
      "        (ADR-011) ; --single-process : un seul processus pour tous (comportement d'avant) ;\n"
      "        le premier processus n'est que system_server, le processus principal de l'application\n"
      "        est un autre, relancé s'il meurt (ADR-012 M2e) ; --app-in-system-server : le processus\n"
      "        principal de l'application est aussi system_server (comportement d'avant) ;\n"
      "        le processus de l'application est préparé pendant que system_server démarre, comme par le\n"
      "        zygote d'Android ; --no-prepared : démarré seulement quand il est demandé ;\n"
      "      --data-dir <dossier> : bac à sable des zones inscriptibles (/data, /sdcard) ;\n"
      "      --apex-cache <dossier|none> : modules APEX décompressés gardés d'un lancement à l'autre\n"
      "        (défaut : %LOCALAPPDATA%\\AnyAndroid\\apex ; none : décompressés à chaque lancement) ;\n"
      "      --profile : à la fin, les méthodes les plus coûteuses (instructions, appels) sur stderr.\n"
      "      --trace-services : écrit sur stdout chaque appel du framework aux services de l'hôte.\n"
      "      --frame-out <fichier.png> : écrit chaque image publiée par une fenêtre (la dernière reste).\n"
      "      --window [--title <texte>] : montre l'écran de l'appareil dans une fenêtre Windows (images\n"
      "        publiées par le vrai framework) ; la souris et le clavier en sont les entrées (clic :\n"
      "        toucher, clics droit et du milieu et survol : souris, molette : défilement, zoom avec Ctrl,\n"
      "        Échap : retour), un écran tactile aussi ; la fermer termine le processus.\n"
      "      --input \"<étapes>\" : entrées scriptées, étapes séparées par ';' ou des retours à la ligne :\n"
      "        after-frames N (attend N images publiées), tap X Y, press X Y MS (appui long),\n"
      "        swipe X1 Y1 X2 Y2 [MS] (glissement), drag X1 Y1 X2 Y2 [MS] (après un appui long), key NOM|CODE, text <caractères>,\n"
      "        keys [SHIFT+|CTRL+|ALT+|ALTGR+]NOM [MS] (clavier du PC), keyboard <fichier.kcm> (sa disposition),\n"
      "        pinch X Y DE À [MS] (deux doigts, leur écart), mouse X Y [left|right|middle[+…]] (souris du PC et\n"
      "        boutons tenus), mouse-leave, wheel X Y CRANS [HORIZONTAL], zoom X Y ÉCHELLE (pavé tactile),\n"
      "        copy <caractères>, copy-file <fichier>, copy-image <fichier.png> (un autre programme du PC les copie),\n"
      "        drop-file X Y <fichier> (glissé là depuis le PC),\n"
      "        wait-copy MS (attend qu'une application copie vers le PC, MS ms au plus),\n"
      "        sleep MS, settle MS (attend la fin des événements puis MS ms sans nouvelle image),\n"
      "        wait-pixel X Y #RRVVBB MS (attend cette couleur sur l'écran, MS ms au plus),\n"
      "        rotate 0|90|180|270 (tourne l'appareil ; touchers suivants dans l'écran tourné), quit.\n"
      "      --trace-input : écrit sur stdout une ligne par événement d'entrée terminé.\n"
      "      --host-notifications : montre les notifications Android dans celles de Windows\n"
      "        (toujours avec --window).\n"
      "      --push <fichier>=<chemin> : copie un fichier de l'hôte sur l'appareil avant le démarrage\n"
      "        (comme adb push ; par exemple un document dans /sdcard) ; répétable.\n"
      "      --audio-summary : aucun son vers la sortie de l'hôte ; à la fin, une ligne par piste\n"
      "        audio (trames lues et rendues, crête, somme de contrôle).\n"
      "      --wall-clock AAAA-MM-JJTHH:MM:SSZ : l'horloge murale part de cet instant (UTC) puis\n"
      "        avance normalement (dates affichées reproductibles).\n"
      "      --timezone <Europe/Paris>, --locale <fr-FR> : fuseau horaire et langue de l'appareil ; par\n"
      "        défaut ceux de Windows avec --window, sinon GMT et l'anglais.\n"
      "  libcore natives --bootclasspath <dossier> [--libcore-only] [--all] [--core] [--orphans]\n"
      "      Couverture des méthodes natives de la libcore par AnyAndroid ; --core liste les membres\n"
      "      des classes du cœur de la VM référencés mais absents ; --orphans, les liaisons qui ne\n"
      "      correspondent à aucune méthode native réelle.\n"
      "  compat [--markdown]\n"
      "      Affiche la matrice des API Android/Java prises en charge.\n"
      "  gaps <fichier.apk|.apks|.xapk>... [--markdown] [--top <n>] [--output <fichier>]\n"
      "      Analyse d'écart sur des APK réels (ex. GmsCore, GSF, Play Store) : API manquantes classées\n"
      "      par nombre d'appels, capacités requises (natif, Binder, threads...), prérequis.\n"
      "  image info <image>                       format, partitions et propriétés d'une image système\n"
      "  image ls <image> [chemin]                liste un répertoire de l'image\n"
      "  image cat <image> <chemin> --output <f>  extrait un fichier de l'image\n"
      "  image probe <fichier.png> <x>,<y>...     couleur de pixels d'une image PNG (de --frame-out)\n"
      "  image bootclasspath <image> --output <dossier> [--partition <nom>]\n"
      "      Extrait la libcore d'AOSP (chemin de classes d'amorçage, données ICU et fuseaux horaires)\n"
      "      d'une image système : system.img brute ou sparse, super.img, ext4 ou EROFS.\n"
      "  resources <framework-res.apk> [<app.apk>...] [--get <id|nom>] [--locale <bcp47>] [--density <dpi>]\n"
      "            [--locales]\n"
      "      Lit les ressources compilées (resources.arsc) comme AssetManager2 : paquets, valeur\n"
      "      choisie pour une configuration, styles avec leurs parents.\n"
      "  version | help\n"
      "\n"
      "Options globales :\n"
      "  --log-level <trace|debug|info|warn|error|off>   (défaut : warn ; info pour run)\n"
      "  --log-file <fichier.jsonl>                       journal structuré JSONL\n"
      "  --trace                                          trace chaque appel au pont framework\n"
      "\n"
      "Codes de sortie : 0 succès, 1 erreur de l'application, 2 usage ou fichier illisible,\n"
      "  3 non implémenté, 4 APK incompatible (lancement refusé), 5 lancement non confirmé.\n"
      "\n"
      "Commandes prévues (phase 5, non implémentées) : install, list, launch, stop, logs, uninstall.\n");
}

struct Args {
  std::string command;
  std::vector<std::string> positional;
  std::map<std::string, std::string> options;  // "--x" -> value ("" for flags)
  std::vector<std::string> pushes;             // every --push of exec, in order
  bool has(const std::string& k) const { return options.count(k) > 0; }
  std::string get(const std::string& k, const std::string& def = {}) const {
    auto it = options.find(k);
    return it == options.end() ? def : it->second;
  }
};

bool parse_args(const std::vector<std::string>& argv, Args& a) {
  static const std::set<std::string> with_value = {"--log-level", "--log-file", "--disasm", "--activity",
                                                   "--script",    "--do",       "--max-instructions", "--top", "--output",
                                                   "--partition", "--bootclasspath", "--system-image", "--data-dir", "--host-dex",
                                                   "--get",       "--locale",   "--density", "--frame-out", "--title",
                                                   "--input", "--wall-clock", "--lib", "--call", "--process", "--binder-pipe",
                                                   "--uid", "--wall-clock-offset", "--push", "--apk", "--argv-hex",
                                                   "--env-hex", "--dir", "--apex-cache", "--timezone", "--launched-apk"};
  for (size_t i = 1; i < argv.size(); ++i) {
    const std::string& s = argv[i];
    if (a.command.empty() && !text::starts_with(s, "--")) {
      a.command = s;
    } else if (text::starts_with(s, "--") && a.command != "exec") {
      if (with_value.count(s)) {
        if (i + 1 >= argv.size()) {
          err("valeur manquante après " + s);
          return false;
        }
        a.options[s] = argv[++i];
      } else {
        a.options[s] = "";
      }
    } else if (a.command == "exec" && a.positional.size() < 2 && text::starts_with(s, "--")) {
      // exec: options before the class name; everything after belongs to main().
      if (with_value.count(s) && i + 1 < argv.size()) {
        a.options[s] = argv[++i];
        if (s == "--push") a.pushes.push_back(argv[i]);
      } else {
        a.options[s] = "";
      }
    } else {
      a.positional.push_back(s);
    }
  }
  return true;
}

// A posted frame as an RGBA PNG (alpha unpremultiplied, as PNG stores it).
void write_frame_png(const fs::path& path, const bridge::PostedFrame& f) {
  if (!f.pixels || f.width <= 0 || f.height <= 0) return;
  std::vector<uint8_t> rgba(f.pixels->size() * 4);
  std::memcpy(rgba.data(), f.pixels->data(), rgba.size());
  for (size_t i = 0; i < rgba.size(); i += 4) {
    uint32_t alpha = f.opaque ? 255 : rgba[i + 3];
    if (alpha != 0 && alpha != 255) {
      for (size_t c = 0; c < 3; c++) rgba[i + c] = uint8_t(std::min<uint32_t>(255, (rgba[i + c] * 255 + alpha / 2) / alpha));
    }
    rgba[i + 3] = uint8_t(alpha);
  }
  size_t length = 0;
  void* png = tdefl_write_image_to_png_file_in_memory_ex(rgba.data(), f.width, f.height, 4, &length, 6, MZ_FALSE);
  if (!png) {
    err("image " + std::to_string(f.frame_number) + " : encodage PNG impossible");
    return;
  }
  try {
    // Written aside then renamed over the previous frame: the file always holds a whole image,
    // even when the process ends (input script's quit) while a frame of an animation is written.
    fs::path partial = path;
    partial += ".part";
    write_file(partial, std::span<const uint8_t>(static_cast<const uint8_t*>(png), length));
    fs::rename(partial, path);
  } catch (const std::exception& e) {
    err("image non écrite : " + std::string(e.what()));
  }
  mz_free(png);
}

bool setup_logging(const Args& a, log::Level fallback) {
  log::Level level = fallback;
  if (a.has("--trace")) level = log::Level::Trace;
  if (a.has("--log-level") && !log::parse_level(a.get("--log-level"), level)) {
    err("niveau de journal inconnu : " + a.get("--log-level"));
    return false;
  }
  log::set_level(level);
  if (a.has("--log-file") && !log::open_jsonl(path_from_utf8(a.get("--log-file")))) {
    err("impossible d'ouvrir le journal " + a.get("--log-file"));
    return false;
  }
  return true;
}

std::unique_ptr<apk::LoadedApk> load(const std::string& path) {
  try {
    return apk::load_apk(path_from_utf8(path));
  } catch (const std::exception& e) {
    err("APK illisible : " + std::string(e.what()));
    return nullptr;
  }
}

// anyandroid-host.dex next to the executable (built with AA_ANDROID_HOST), or
// an empty path.
fs::path default_host_dex() {
  wchar_t buf[MAX_PATH];
  DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return {};
  return fs::path(std::wstring(buf, n)).parent_path() / "anyandroid-host.dex";
}

// A phone-like configuration (AnyAndroid's default window).
res::ResConfig device_config(const std::string& locale, uint16_t density) {
  res::ResConfig config;
  config.set_bcp47_locale(locale);
  config.density = density;
  config.sdk_version = 37;
  config.screen_width_dp = 411;
  config.screen_height_dp = 914;
  config.smallest_screen_width_dp = 411;
  config.orientation = 1;
  config.touchscreen = 3;
  config.screen_layout = 0x42;  // normal, left to right
  config.ui_mode = 0x11;        // normal, not night
  return config;
}

// Resources of an APK for `run`: the bridge widgets use dp as Windows units,
// the backends scale them to the monitor (hence mdpi).
std::shared_ptr<res::AssetManager> app_resources(const apk::LoadedApk& apk, const std::string& locale) {
  if (!apk.has_resources_arsc) return nullptr;
  auto bytes = read_file(apk.path, 1ull << 30);
  auto assets = res::ApkAssets::load_apk(path_utf8(apk.path), std::move(bytes), 0);
  auto am = std::make_shared<res::AssetManager>();
  am->set_apk_assets({assets});
  am->set_configurations({device_config(locale, res::ResConfig::kDensityMedium)});
  return am;
}

// Registry with every native class, for static evaluation only.
struct StaticRegistry {
  bridge::NullHost host;
  rt::NativeRegistry registry;
  StaticRegistry() {
    rt::register_core_classes(registry);
    bridge::install(registry, host);
  }
};

std::string disassemble_classes(const apk::LoadedApk& apk, const std::string& which) {
  std::string o;
  for (const auto& part : apk.dex) {
    if (!part.file) continue;
    const dex::DexFile& d = *part.file;
    for (uint32_t c = 0; c < d.num_class_defs(); ++c) {
      const dex::ClassDef& def = d.class_def(c);
      std::string desc = d.type_descriptor(def.class_idx);
      if (which != "all" && desc != which && text::descriptor_to_java(desc) != which) continue;
      o += "classe " + text::descriptor_to_java(desc);
      if (def.superclass_idx != dex::kNoIndex) o += " extends " + text::descriptor_to_java(d.type_descriptor(def.superclass_idx));
      o += "  [" + part.entry + "]\n";
      dex::ClassData cd = d.class_data(def);
      for (const auto* list : {&cd.direct_methods, &cd.virtual_methods}) {
        for (const auto& m : *list) {
          o += "  méthode " + d.pretty_method(m.method_idx) + " (accès " + hex(m.access_flags) + ")\n";
          if (!m.code_off) continue;
          try {
            dex::CodeItem code = d.code_item(m.code_off);
            std::span<const uint16_t> insns(code.insns);
            o += "    .registers " + std::to_string(code.registers_size) + "\n";
            for (uint32_t pc = 0; pc < insns.size();) {
              if (uint32_t pu = dex::payload_units(insns, pc)) {
                char buf[64];
                std::snprintf(buf, sizeof buf, "    %04x: <données, %u unités>\n", pc, pu);
                o += buf;
                pc += pu;
                continue;
              }
              dex::Decoded dec = dex::decode(insns, pc);
              char buf[16];
              std::snprintf(buf, sizeof buf, "    %04x: ", pc);
              o += buf + dex::disassemble(&d, dec, pc) + "\n";
              pc += dec.units;
            }
            for (const auto& t : code.tries) {
              char buf[64];
              std::snprintf(buf, sizeof buf, "    try %04x..%04x -> gestionnaire #%u\n", t.start_addr,
                            t.start_addr + t.insn_count, t.handler);
              o += buf;
            }
          } catch (const FormatError& e) {
            o += std::string("    <code invalide : ") + e.what() + ">\n";
          }
        }
      }
    }
  }
  if (o.empty()) o = "aucune classe correspondante : " + which + "\n";
  return o;
}

std::vector<std::unique_ptr<apk::LoadedApk>> load_all(const std::vector<std::string>& paths) {
  std::vector<std::unique_ptr<apk::LoadedApk>> out;
  for (const auto& p : paths) {
    try {
      for (auto& apk : apk::load_package(path_from_utf8(p))) out.push_back(std::move(apk));
    } catch (const std::exception& e) {
      err("APK illisible : " + p + " : " + e.what());
      return {};
    }
  }
  return out;
}

int cmd_inspect(const Args& a) {
  if (a.positional.empty()) {
    usage();
    return kUsage;
  }
  auto apks = load_all(a.positional);
  if (apks.empty()) return kUsage;
  StaticRegistry reg;
  bool json = a.has("--json");
  if (json && apks.size() > 1) out("[\n");
  for (size_t i = 0; i < apks.size(); ++i) {
    const apk::LoadedApk& apk = *apks[i];
    bool is_split = apk.manifest && !apk.manifest->split.empty();
    compat::Report report = compat::evaluate(apk, reg.registry, is_split ? compat::Mode::kExec : compat::Mode::kApp);
    if (json) {
      if (i) out(",\n");
      out(compat::render_json(apk, report));
    } else {
      if (apks.size() > 1) out(std::string(i ? "\n" : "") + "=== " + path_utf8(apk.path) + " ===\n");
      compat::RenderOptions o;
      o.all_apis = a.has("--all-apis");
      o.manifest_xml = a.has("--manifest");
      o.classes = a.has("--classes");
      out(compat::render_text(apk, report, o));
    }
    if (a.has("--disasm")) out("\n" + disassemble_classes(apk, a.get("--disasm")));
  }
  if (json && apks.size() > 1) out("]\n");
  return kOk;
}

int cmd_gaps(const Args& a) {
  if (a.positional.empty()) {
    usage();
    return kUsage;
  }
  auto apks = load_all(a.positional);
  if (apks.empty()) return kUsage;
  std::vector<const apk::LoadedApk*> ptrs;
  for (const auto& p : apks) ptrs.push_back(p.get());
  StaticRegistry reg;
  compat::GapReport g = compat::analyze_gaps(ptrs, reg.registry);
  size_t top = a.has("--top") ? size_t(std::stoul(a.get("--top"))) : 25;
  std::string text = compat::render_gaps(g, a.has("--markdown"), top);
  if (a.has("--output")) {
    write_text_file(path_from_utf8(a.get("--output")), text);
    out("rapport écrit dans " + a.get("--output") + "\n");
  } else {
    out(text);
  }
  return kOk;
}

bool confirm_launch(const apk::LoadedApk& apk, const std::string& label) {
  std::string prompt = "Lancer « " + label + " » (SHA-256 " + apk.sha256.substr(0, 16) +
                       "…) ? Le code de cet APK va s'exécuter sur cette machine. [o/N] ";
  if (!_isatty(_fileno(stdin))) {
    err("lancement non confirmé : entrée non interactive (utilisez --yes pour confirmer explicitement)");
    return false;
  }
  out(prompt);
  std::string answer;
  std::getline(std::cin, answer);
  answer = text::trim(answer);
  return answer == "o" || answer == "O" || answer == "oui" || answer == "y" || answer == "yes";
}

void report_runtime(const rt::Runtime& rt) {
  const auto& s = rt.stats();
  log::info("runtime", "instructions exécutées : " + std::to_string(s.instructions) + ", appels : " +
                           std::to_string(s.invocations) + " (dont " + std::to_string(s.native_calls) +
                           " vers le pont), objets vivants : " + std::to_string(rt.object_count()) + ", collectes : " +
                           std::to_string(rt.gc_stats().collections) + ", threads démarrés : " +
                           std::to_string(s.threads_started));
  for (const auto& api : rt.unsupported_apis()) log::warn("runtime", "API non implémentée rencontrée : " + api, api);
  for (const auto& api : rt.stub_apis()) log::info("runtime", "API simulée utilisée : " + api);
}

// `exec --profile`: the methods that executed the most instructions in their
// own frames, then the most called ones.
void report_profile(rt::Runtime& rt) {
  std::vector<const rt::Method*> methods;
  for (rt::Class* c : rt.loaded_classes()) {
    for (const auto& m : c->methods) {
      if (m->profile_calls || m->profile_instructions) methods.push_back(m.get());
    }
  }
  auto print = [&](const char* title, auto key) {
    std::sort(methods.begin(), methods.end(), [&](const rt::Method* x, const rt::Method* y) { return key(x) > key(y); });
    err(title);
    for (size_t i = 0; i < std::min<size_t>(methods.size(), 25); ++i) {
      const rt::Method* m = methods[i];
      err("  " + std::to_string(m->profile_instructions) + " instr.  " + std::to_string(m->profile_calls) + " appels  " +
          m->pretty());
    }
  };
  print("Profil : méthodes par instructions exécutées (hors appelées)",
        [](const rt::Method* m) { return m->profile_instructions; });
  print("Profil : méthodes par nombre d'appels", [](const rt::Method* m) { return m->profile_calls; });
}

int cmd_run(const Args& a) {
  if (a.positional.size() != 1) {
    usage();
    return kUsage;
  }
  auto apk = load(a.positional[0]);
  if (!apk) return kUsage;
  StaticRegistry reg;
  compat::Report report = compat::evaluate(*apk, reg.registry);
  for (const auto& f : report.findings) {
    if (f.severity == compat::Severity::kBlocking) log::error("compat", f.message);
    else if (f.severity == compat::Severity::kWarning) log::warn("compat", f.message);
  }
  if (!apk->manifest) {
    err("manifeste illisible : lancement impossible");
    return kRefused;
  }
  std::string activity = a.get("--activity", report.launch_activity);
  if (!activity.empty()) activity = apk::resolve_class_name(apk->manifest->package, activity);
  if (report.verdict == compat::Verdict::kIncompatible && !a.has("--force")) {
    err("APK incompatible avec le prototype (voir `anyandroid inspect`) : lancement refusé. --force pour passer outre.");
    return kRefused;
  }
  if (activity.empty()) {
    err("aucune activité à lancer");
    return kRefused;
  }
  bool any_dex = false;
  for (const auto& p : apk->dex) any_dex |= p.file != nullptr;
  if (!any_dex) {
    err("aucun code DEX valide : lancement impossible");
    return kRefused;
  }
  const apk::Manifest& m = *apk->manifest;
  std::string label = m.app_label.empty() || m.app_label[0] == '@' ? m.package : m.app_label;
  if (!a.has("--yes") && !confirm_launch(*apk, label)) return kDeclined;

  rt::RuntimeOptions ro;
  ro.trace = a.has("--trace");
  rt::Runtime runtime(ro);
  for (const auto& p : apk->dex) {
    if (p.file) runtime.add_dex(p.file.get());
  }
  lifecycle::AppOptions ao;
  if (a.has("--max-instructions")) ao.max_instructions_per_event = std::stoull(a.get("--max-instructions"));
  try {
    ao.resources = app_resources(*apk, a.has("--locale") ? a.get("--locale") : aa::windows_locale());
  } catch (const std::exception& e) {
    log::warn("ressources", std::string("resources.arsc illisible, ressources indisponibles : ") + e.what());
  }

  std::unique_ptr<ui::Backend> backend;
  if (a.has("--headless") || a.has("--script") || a.has("--do")) {
    std::string script = a.get("--do");
    if (a.has("--script")) script = read_text_file(path_from_utf8(a.get("--script"))) + "\n" + script;
    backend = std::make_unique<backend::HeadlessBackend>(script, stdout);
  } else {
    backend = std::make_unique<backend::Win32Backend>();
  }
  lifecycle::AppHost host(runtime, m, *backend, ao);
  bridge::install(runtime.registry(), host);
  log::info("hôte", "lancement de " + m.package + " / " + activity);
  int code = host.run(activity);
  {
    rt::Runtime::Scope scope(runtime, "main");
    report_runtime(runtime);
  }
  return code;
}

// The display of the emulated device (DisplayService of the host code).
using bridge::kDisplayHeight;
using bridge::kDisplayWidth;

// The file of --frame-out, written on a thread of its own: frames are presented on the threads that
// read the other processes' messages, and a system call of an application that animates (the Play
// Store's progress wheel) waited there behind the PNG of each of its frames, for up to 90 s. The
// latest frame is kept, the ones it overtakes are skipped, and finish() writes the last one.
class FrameFile {
 public:
  explicit FrameFile(fs::path path) : path_(std::move(path)) {
    std::thread([this] { run(); }).detach();  // never destroyed: it lives as long as the process
  }
  void put(const bridge::PostedFrame& f) {
    std::lock_guard<std::mutex> guard(lock_);
    if (f.frame_number <= latest_.frame_number) return;
    latest_ = f;
    changed_.notify_all();
  }
  // Returns once the latest frame at the call is in the file.
  void finish() {
    std::unique_lock<std::mutex> guard(lock_);
    finishing_ = true;
    changed_.notify_all();
    const int64_t last = latest_.frame_number;
    changed_.wait(guard, [&] { return written_ >= last; });
  }

 private:
  void run() {
    std::unique_lock<std::mutex> guard(lock_);
    for (;;) {
      changed_.wait(guard, [&] { return latest_.frame_number > written_; });
      const bridge::PostedFrame f = latest_;
      guard.unlock();
      write_frame_png(path_, f);
      guard.lock();
      written_ = f.frame_number;
      changed_.notify_all();
      // An animation: four files a second are enough to look at, and leave the processor to it.
      changed_.wait_for(guard, std::chrono::milliseconds(250), [&] { return finishing_; });
    }
  }

  const fs::path path_;
  std::mutex lock_;
  std::condition_variable changed_;
  bridge::PostedFrame latest_;
  int64_t written_ = 0;
  bool finishing_ = false;
};
FrameFile* g_frame_file = nullptr;  // of `exec --frame-out`, set before any other thread

// How long an input script's `after-frames` waits.
constexpr int64_t kInputFramesTimeoutSeconds = 240;

// Frames posted since the start and the latest one, for the input script (`after-frames`,
// `wait-pixel`). Shared with the script's thread, which may outlive cmd_exec.
struct FrameCounter {
  std::mutex lock;
  std::condition_variable posted;
  uint64_t count = 0;
  bridge::PostedFrame latest;  // by its number, as the file of --frame-out

  // The latest frame's pixel as 0xRRGGBB (its bytes in memory: R, G, B, A); nullopt without a
  // frame or outside it. Called with the lock held.
  std::optional<uint32_t> pixel(int32_t x, int32_t y) const {
    if (!latest.pixels || x < 0 || y < 0 || x >= latest.width || y >= latest.height) return std::nullopt;
    uint32_t p = (*latest.pixels)[size_t(y) * size_t(latest.width) + size_t(x)];
    return (p & 0xFF) << 16 | (p & 0xFF00) | ((p >> 16) & 0xFF);
  }
};

// `exec --input`: the script runs on its own thread, the events going
// through the bridge's input dispatcher; `quit` ends the process.
void print_audio_summary();
[[noreturn]] void end_process(int code);

void start_input_script(std::vector<backend::InputStep> steps, std::shared_ptr<FrameCounter> frames) {
  std::thread([steps = std::move(steps), frames] {
    backend::InputScriptHooks hooks;
    hooks.wait_for_frames = [frames](uint64_t n) {
      std::unique_lock<std::mutex> guard(frames->lock);
      return frames->posted.wait_for(guard, std::chrono::seconds(kInputFramesTimeoutSeconds),
                                     [&] { return frames->count >= n; });
    };
    hooks.wait_for_quiet_frames = [frames](uint64_t quiet_ms) {
      auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(kInputFramesTimeoutSeconds);
      std::unique_lock<std::mutex> guard(frames->lock);
      while (std::chrono::steady_clock::now() < deadline) {
        uint64_t seen = frames->count;
        auto changed = [&] { return frames->count != seen; };
        if (!frames->posted.wait_for(guard, std::chrono::milliseconds(quiet_ms), changed)) return true;
      }
      return false;
    };
    hooks.wait_for_pixel = [frames](int32_t x, int32_t y, uint32_t rgb, uint64_t timeout_ms, std::string* seen) {
      std::unique_lock<std::mutex> guard(frames->lock);
      if (frames->posted.wait_for(guard, std::chrono::milliseconds(timeout_ms),
                                  [&] { return frames->pixel(x, y) == rgb; })) {
        return true;
      }
      char text[16] = "aucune image";
      if (auto p = frames->pixel(x, y)) std::snprintf(text, sizeof text, "#%06X", unsigned(*p));
      *seen = text;
      return false;
    };
    hooks.quit = [](int code) {
      print_audio_summary();
      end_process(code);
    };
    hooks.error = [](const std::string& message) { err(message); };
    backend::run_input_script(steps, hooks);
  }).detach();
}

// --audio-summary: what each track of the output rendered (deterministic, for the e2e tests).
void print_audio_summary() {
  for (const std::string& line : bridge::audio::output_summary()) out(line + "\n");
}

// Ends the process as an Android one ends (exit_group): every other thread stops at once, those a
// loaded .so made too (Cronet's network and pool threads, the ALooper watcher of the bionic shims),
// before anything they use is destroyed. Returning would destroy the runtime (its VFS, the
// bridge's state) and then the static objects while they still run.
[[noreturn]] void end_process(int code) {
  if (g_frame_file) g_frame_file->finish();
  std::cout.flush();
  std::cerr.flush();
  std::fflush(nullptr);
  ExitProcess(UINT(code));
}

// A file of the device from a system image: a path of the system partition (with /system before
// it for a system-as-root image: /product is /system/product), or of an APEX module under /apex
// (MediaProvider of com.android.mediaprovider), read through the module's payload as /apex
// serves it.
std::vector<uint8_t> read_device_file(std::unique_ptr<image::FileSystem> fsys, const std::string& device,
                                      std::shared_ptr<const image::ApexCache> cache = nullptr) {
  if (text::starts_with(device, "/apex/")) {
    auto apexes = vfs::apex_mount(std::make_shared<image::SystemImage>(std::move(fsys)), std::move(cache));
    auto f = apexes->open(device.substr(5), 0, 0);
    std::vector<uint8_t> bytes(size_t(f->stat().size));
    size_t got = 0;
    while (got < bytes.size()) {
      size_t n = f->read(got, std::span<uint8_t>(bytes.data() + got, bytes.size() - got));
      if (n == 0) break;
      got += n;
    }
    bytes.resize(got);
    return bytes;
  }
  try {
    return fsys->read_file(device, 2ull << 30);
  } catch (const std::exception&) {
    return fsys->read_file("/system" + device, 2ull << 30);
  }
}

// Where the decompressed APEX modules are kept between runs: --apex-cache, by default the user's
// local application data. Outside --data-dir, which is one device's state: every device started
// from the same image shares them. Empty: not kept.
fs::path apex_cache_root(const Args& a) {
  if (a.has("--apex-cache")) {
    const std::string dir = a.get("--apex-cache");
    return dir.empty() || dir == "none" ? fs::path() : fs::absolute(path_from_utf8(dir));
  }
  const wchar_t* local = _wgetenv(L"LOCALAPPDATA");
  return local && *local ? fs::path(local) / "AnyAndroid" / "apex" : fs::path();
}

std::shared_ptr<const image::ApexCache> apex_cache(const Args& a) {
  return image::ApexCache::open(apex_cache_root(a), path_from_utf8(a.get("--system-image")));
}

fs::path host_dex_file(const Args& a);

// The system applications that come with the host instead of the image (apps/, HostApps.java), each in the directory of the
// device that has its name, /vendor/app/<name>/<name>.apk, and in a file beside the host's DEX.
struct HostApp {
  std::string name, file;
  std::string directory() const { return "/vendor/app/" + name; }
  std::string apk() const { return directory() + "/" + name + ".apk"; }
};
const HostApp kHostApps[] = {{"SpeechEngine", "anyandroid-speech.apk"},
                             {"Printers", "anyandroid-print.apk"},
                             {"SpeechRecognition", "anyandroid-recognition.apk"},
                             {"ScreenLock", "anyandroid-credential.apk"}};
// Empty when this build has not made it.
fs::path host_app_file(const Args& a, const HostApp& app) {
  const fs::path dex = host_dex_file(a), apk = dex.parent_path() / app.file;
  return !dex.empty() && fs::exists(apk) ? apk : fs::path();
}

// The bytes of the APK an exec names: a file of the host, "image:<device path>" (a system
// application of --system-image, ADR-012) or "data:/data/app/..." (an application installed at
// run time, in the shared /data/app of --data-dir). Throws.
std::vector<uint8_t> read_app_file(const Args& a, const std::string& file) {
  for (const HostApp& app : kHostApps) {
    if (file == "image:" + app.apk()) return read_file(host_app_file(a, app), 64u << 20);
  }
  if (text::starts_with(file, "image:")) {
    if (!a.has("--system-image")) throw std::runtime_error("image: demande --system-image");
    image::OpenedImage img = image::open_image(path_from_utf8(a.get("--system-image")));
    auto fsys = image::open_filesystem(img.source);
    return read_device_file(std::move(fsys), file.substr(6), apex_cache(a));
  }
  if (text::starts_with(file, "data:/data/app/")) {
    // An application installed at run time (PackageInstallerService): its APK in the shared
    // /data/app of the data directory (vfs::make_android_vfs), "data:<device path>".
    if (!a.has("--data-dir")) throw std::runtime_error("data: demande --data-dir");
    return read_file(path_from_utf8(a.get("--data-dir")) / "app" / path_from_utf8(file.substr(15)), 512u << 20);
  }
  return read_file(path_from_utf8(file), 512u << 20);
}

// The x86_64 libraries are served at /data/app/<package>/lib/x86_64 (G4); an APK without them has
// its arm64-v8a ones served at lib/arm64 when the AArch64 translator is built (ADR-013), as
// PackageManagerService picks the first ABI of the device's list the APK has (x86_64, then
// arm64-v8a with a native bridge). armeabi-v7a and x86 cannot run. `apks`: the base and the splits.
// Returns the lib directory's ABI.
std::string collect_native_libs(const std::vector<const apk::LoadedApk*>& apks,
                                std::map<std::string, std::shared_ptr<const std::vector<uint8_t>>>& native_libs) {
  auto collect = [&](const std::string& abi) {
    for (const apk::LoadedApk* apk : apks) {
      for (const auto& lib : apk->native_libs) {
        std::string name = lib.path.substr(lib.path.rfind('/') + 1);
        if (lib.abi == abi && lib.path == "lib/" + abi + "/" + name && apk->zip) {
          native_libs[name] = std::make_shared<const std::vector<uint8_t>>(apk->zip->read(lib.path));
        }
      }
    }
  };
  collect("x86_64");
#ifdef AA_HAVE_ARM64
  if (native_libs.empty()) {
    collect("arm64-v8a");
    if (!native_libs.empty()) return "arm64";
  }
#endif
  return "x86_64";
}

// The splits of an application installed at run time, beside its base APK (PackageService.install).
// Their code and resources are read by the framework; their libraries, here.
std::vector<std::unique_ptr<apk::LoadedApk>> read_splits(const Args& a, const std::string& file) {
  std::vector<std::unique_ptr<apk::LoadedApk>> splits;
  if (!text::starts_with(file, "data:/data/app/") || !a.has("--data-dir")) return splits;
  const fs::path base = path_from_utf8(a.get("--data-dir")) / "app" / path_from_utf8(file.substr(15));
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(base.parent_path(), ec)) {
    if (entry.path() == base || entry.path().extension() != ".apk") continue;
    apk::LoadOptions options;
    options.inspect = false;
    auto bytes = std::make_shared<const std::vector<uint8_t>>(read_file(entry.path(), 512u << 20));
    splits.push_back(apk::load_apk_bytes(bytes, *bytes, entry.path(), options));
  }
  return splits;
}

// The application an `exec` process runs: its APK, or a DEX file alone.
struct ExecApp {
  std::string package = "exec";
  std::unique_ptr<apk::LoadedApk> apk;
  std::vector<std::unique_ptr<dex::DexFile>> owned;
  std::vector<const dex::DexFile*> dex_files;
  // In libcore mode the file is also served as /data/app/<package>/base.apk,
  // the class path of the system class loader (ADR-006 J2).
  std::shared_ptr<const std::vector<uint8_t>> bytes;
  std::map<std::string, std::shared_ptr<const std::vector<uint8_t>>> native_libs;  // lib/<native_abi_dir>
  std::string native_abi_dir = "x86_64";
};

// Reads it, with the uid and the permissions its process gets. `uid`: the one the first process's
// PackageManagerService gave its package (ADR-012), or -1. False once the reason has been told.
bool load_exec_app(const Args& a, const std::string& file, int32_t uid, ExecApp& app) {
  try {
    // ADR-012: an APK of the system image (a system application's process, started by the first
    // process), "image:<device path>", read from --system-image.
    std::vector<uint8_t> bytes = read_app_file(a, file);
    const bool dex_file = bytes.size() >= 4 && bytes[0] == 'd' && bytes[1] == 'e' && bytes[2] == 'x' && bytes[3] == '\n';
    app.bytes = std::make_shared<const std::vector<uint8_t>>(std::move(bytes));
    if (dex_file) {
      for (auto& d : dex::DexFile::open_all(app.bytes, *app.bytes, file)) {
        app.owned.push_back(std::move(d));
        app.dex_files.push_back(app.owned.back().get());
      }
    } else {
      apk::LoadOptions options;
      options.inspect = false;
      app.apk = apk::load_apk_bytes(app.bytes, *app.bytes, path_from_utf8(file), options);
      for (const auto& p : app.apk->dex) {
        if (p.file) app.dex_files.push_back(p.file.get());
        else err(p.entry + " ignoré : " + p.error);
      }
      if (app.apk->manifest) {
        app.package = app.apk->manifest->package;
        const auto& perms = app.apk->manifest->permissions;
        bridge::libcore_config().internet =
            std::find(perms.begin(), perms.end(), "android.permission.INTERNET") != perms.end();
        if (uid < 0) uid = bridge::shared_user_uid(app.apk->manifest->shared_user_id);
        if (uid >= 0) bridge::libcore_config().uid = uid, vfs::owner_uid() = uint32_t(uid);
      }
      const std::vector<std::unique_ptr<apk::LoadedApk>> splits = read_splits(a, file);
      std::vector<const apk::LoadedApk*> apks = {app.apk.get()};
      for (const auto& split : splits) apks.push_back(split.get());
      app.native_abi_dir = collect_native_libs(apks, app.native_libs);
      if (!app.apk->native_libs.empty() && app.native_libs.empty()) {
        log::warn("compat", "bibliothèques natives présentes, aucune pour x86_64 : elles ne seront pas chargées");
      }
    }
  } catch (const std::exception& e) {
    err("fichier illisible : " + std::string(e.what()));
    return false;
  }
  // android:hasCode="false": an application of the platform's classes and of its own native code.
  const bool codeless = app.apk && app.apk->manifest && app.apk->dex.empty() && a.has("--bootclasspath");
  if (app.dex_files.empty() && !codeless) {
    err("aucun code DEX exécutable");
    return false;
  }
  return true;
}

// The host directory of the device's writable areas (/data, /sdcard).
fs::path data_root(const Args& a) {
  if (a.has("--data-dir")) return path_from_utf8(a.get("--data-dir"));
  fs::path bcp_dir = path_from_utf8(a.get("--bootclasspath"));
  if (fs::is_directory(bcp_dir)) return fs::absolute(bcp_dir).parent_path() / "appdata";
  return fs::temp_directory_path() / "AnyAndroid" / "appdata";
}

// AnyAndroid's host code: --host-dex, or the file beside the executable; empty when there is none.
fs::path host_dex_file(const Args& a) {
  fs::path path = a.has("--host-dex") ? path_from_utf8(a.get("--host-dex")) : default_host_dex();
  return !path.empty() && fs::exists(path) ? fs::absolute(path) : fs::path();
}

// How this process starts the others (ADR-011): the same executable and start-up, the same sandbox
// (/data is shared by the processes of a phone), the same APK. `package`: the application's, when
// `file` is an APK.
void set_child_command(const Args& a, const std::string& file, const std::string& package) {
  auto& cfg = bridge::libcore_config();
  wchar_t exe[MAX_PATH * 4];
  DWORD n = GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)));
  if (n > 0 && n < std::size(exe)) cfg.child_executable.assign(exe, n);
  cfg.child_options = {"--bootclasspath", path_utf8(fs::absolute(path_from_utf8(a.get("--bootclasspath")))), "--data-dir",
                       path_utf8(fs::absolute(data_root(a)))};
  auto option = [&](const char* name, const std::string& value) {
    cfg.child_options.push_back(name);
    cfg.child_options.push_back(value);
  };
  if (a.has("--system-image")) {
    option("--system-image", path_utf8(fs::absolute(path_from_utf8(a.get("--system-image")))));
    const fs::path cache = apex_cache_root(a);
    option("--apex-cache", cache.empty() ? "none" : path_utf8(cache));
  }
  if (fs::path host_dex = host_dex_file(a); !host_dex.empty()) option("--host-dex", path_utf8(host_dex));
  if (a.has("--log-level")) option("--log-level", a.get("--log-level"));
  // Silent for all of them: another process may be the one that plays (the speech engine).
  if (a.has("--audio-summary")) cfg.child_options.push_back("--audio-summary");
  // --wall-clock: the children share the first process's clock (the application's main
  // process is one of them with a system_server of its own, ADR-012 M2e).
  if (aa::clock::wall_clock_offset() != 0) {
    option("--wall-clock-offset", std::to_string(aa::clock::wall_clock_offset()));
  }
  // The device's settings, the same for all its processes.
  if (!cfg.time_zone.empty()) option("--timezone", cfg.time_zone);
  if (!cfg.locale.empty()) option("--locale", cfg.locale);
  // The processes of other applications read the APK this one was launched from (LayoutOptions).
  if (a.has("--launched-apk")) {
    option("--launched-apk", a.get("--launched-apk"));
  } else if (!package.empty() && !text::starts_with(file, "image:") && !text::starts_with(file, "data:")) {
    option("--launched-apk", package + "=" + path_utf8(fs::absolute(path_from_utf8(file))));
  }
  // Prepared: none yet, its identity brings it.
  cfg.child_apk = file.empty() || text::starts_with(file, "image:") ? file : path_utf8(fs::absolute(path_from_utf8(file)));
}

// --launched-apk <package>=<host file>.
void set_launched_apk(const Args& a, vfs::LayoutOptions& lo) {
  const std::string value = a.get("--launched-apk");
  const size_t equal = value.find('=');
  if (equal == std::string::npos) return;
  lo.launched_package = value.substr(0, equal);
  lo.launched_apk = path_from_utf8(value.substr(equal + 1));
}

// The time zone and the language of the device: --timezone and --locale, else, for someone in front
// of a window, those of Windows, else Android's own (GMT, English), which do not depend on the host.
bool device_settings(const Args& a) {
  auto& cfg = bridge::libcore_config();
  const bool window = a.has("--window");
  cfg.time_zone = a.has("--timezone") ? a.get("--timezone") : window ? aa::windows_time_zone() : "";
  cfg.locale = a.has("--locale") ? a.get("--locale") : window ? aa::windows_locale() : "";
  const auto made_of = [](const std::string& s, const char* punctuation) {
    return std::all_of(s.begin(), s.end(), [&](char c) {
      return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c && std::strchr(punctuation, c));
    });
  };
  if (!made_of(cfg.time_zone, "/_+-")) {
    err("--timezone : nom de fuseau attendu (Europe/Paris) : " + cfg.time_zone);
    return false;
  }
  if (!made_of(cfg.locale, "-")) {
    err("--locale : étiquette de langue attendue (fr-FR) : " + cfg.locale);
    return false;
  }
  return true;
}

int cmd_exec(const Args& a) {
  // A process prepared before anyone knows what it will be (bridge::prepare_process): the
  // application comes later, on the pipe.
  const bool prepared = a.has("--prepared") && a.has("--binder-pipe") && a.has("--bootclasspath");
  if (a.positional.size() < (prepared ? 1u : 2u)) {
    usage();
    return kUsage;
  }
  std::optional<std::vector<backend::InputStep>> input_steps;
  if (a.has("--input")) {
    std::string why;
    input_steps = backend::parse_input_script(a.get("--input"), kDisplayWidth, kDisplayHeight, &why);
    if (!input_steps) {
      err(why);
      return kUsage;
    }
  }
  const std::string file = prepared ? std::string() : a.positional[0];
  const std::string cls = a.positional[prepared ? 0 : 1];
  // ADR-012 M2e: the application's code runs in other processes, and this one is the system.
  const bool is_system_server = cls == "aa.host.ProcessLauncher" && !a.has("--binder-pipe") && !a.has("--single-process") &&
                                !a.has("--app-in-system-server");
  if (a.has("--wall-clock")) {
    int64_t at = 0;
    if (!aa::clock::parse_utc(a.get("--wall-clock").c_str(), at)) {
      err("--wall-clock : instant UTC attendu (AAAA-MM-JJTHH:MM:SSZ) : " + a.get("--wall-clock"));
      return 2;
    }
    aa::clock::set_wall_clock(at);
  }
  // A child process (ADR-011): its parent's wall clock, as an offset from the host's.
  if (a.has("--wall-clock-offset")) aa::clock::set_wall_clock_offset(std::stoll(a.get("--wall-clock-offset")));
  if (!device_settings(a)) return kUsage;
  ExecApp app;
  if (!prepared && !load_exec_app(a, file, a.has("--uid") ? std::stoi(a.get("--uid")) : -1, app)) return kUsage;
  if (a.has("--bootclasspath")) {
    try {
      set_child_command(a, file, app.apk ? app.package : "");
    } catch (const std::exception& e) {
      err("commande des processus de l'application : " + std::string(e.what()));
      return kUsage;
    }
    // The application's main process, which this one, system_server, will ask for in a moment.
    if (is_system_server && !a.has("--no-prepared") && !host_dex_file(a).empty()) {
      bridge::prepare_process();
    }
  }
  // Libcore mode (G2): AOSP's boot class path replaces the bridge's java.*.
  image::LoadedBootClassPath boot;
  if (a.has("--bootclasspath")) {
    try {
      boot = image::load_boot_classpath(a.get("--bootclasspath"), a.has("--libcore-only"));
    } catch (const std::exception& e) {
      err("chemin de classes d'amorçage illisible : " + std::string(e.what()));
      return kUsage;
    }
    for (const auto& w : boot.warnings) log::warn("libcore", w);
    log::info("libcore", "chemin de classes d'amorçage : " + std::to_string(boot.device_paths.size()) + " archives, " +
                             std::to_string(boot.dex.size()) + " fichiers DEX");
  }
  rt::RuntimeOptions ro;
  ro.trace = a.has("--trace");
  ro.profile = a.has("--profile");
  ro.gc_startup_ms = 10'000;
  if (a.has("--trace-services")) ro.service_trace = stdout;
  rt::Runtime runtime(ro);
  for (const auto& d : boot.dex) runtime.add_boot_dex(d.get());
  // AnyAndroid's host code (system services, ADR-006), after the boot class path.
  std::unique_ptr<dex::DexFile> host_dex;
  if (!boot.dex.empty()) {
    fs::path host_path = host_dex_file(a);
    if (!host_path.empty()) {
      try {
        host_dex = dex::DexFile::open(read_file(host_path, 64u << 20), path_utf8(host_path));
      } catch (const std::exception& e) {
        err("DEX d'hôte illisible : " + std::string(e.what()));
        return kUsage;
      }
      runtime.add_host_dex(host_dex.get());
      log::info("libcore", "DEX d'hôte : " + path_utf8(host_path));
    } else if (a.has("--host-dex")) {
      err("DEX d'hôte introuvable : " + a.get("--host-dex"));
      return kUsage;
    }
  } else if (a.has("--host-dex")) {
    err("--host-dex demande --bootclasspath (le code d'hôte s'appuie sur le vrai framework)");
    return kUsage;
  }
  for (const auto* d : app.dex_files) runtime.add_dex(d);
  lifecycle::ConsoleHost host(app.package);
  bridge::install(runtime.registry(), host);
  // The PC's keyboard: with the window, the layout of Windows; for a test, that of a .kcm overlay (AA_HOST_KEYBOARD).
  if (const wchar_t* keyboard = _wgetenv(L"AA_HOST_KEYBOARD"); keyboard && *keyboard && std::wstring_view(keyboard) != L"none") {
    const std::vector<uint8_t> layout = read_file(fs::path(keyboard), 1u << 20);
    bridge::set_host_keyboard(std::string(layout.begin(), layout.end()));
  }
  // The device's screen: the frames the framework posts, as PNG files and/or
  // in a window (J8). Closing the window ends the process, as Android kills it.
  std::shared_ptr<backend::FrameWindow> screen;
  if (a.has("--window")) {
    std::u16string title = text::utf8_to_utf16(a.has("--title") ? a.get("--title") : "AnyAndroid — " + app.package);
    screen = std::make_shared<backend::FrameWindow>(title, kDisplayWidth, kDisplayHeight);
    if (!screen->ok()) {
      err("fenêtre impossible à créer (pas de bureau ?)");
      return kUsage;
    }
    screen->set_on_close([] { end_process(0); });
    // The window's mouse and keyboard are the device's input (J8).
    screen->set_input({
        [](int32_t action, float x, float y) { bridge::inject_touch(bridge::TouchAction(action), x, y); },
        [](backend::Fingers::Event e) { bridge::inject_fingers(e.action, std::move(e.fingers)); },
        [](float x, float y, int32_t buttons, int32_t meta) { bridge::inject_mouse(x, y, buttons, meta); },
        [] { bridge::inject_mouse_leave(); },
        [](float x, float y, float scale, int32_t meta) {
          if (scale > 0) {
            bridge::inject_pinch(x, y, scale, meta);
          } else {
            bridge::inject_pinch_end();
          }
        },
        [](float x, float y, float h, float v, int32_t meta) { bridge::inject_scroll(x, y, h, v, meta); },
        [](const backend::KeyStroke& k, int32_t meta) {
          bridge::inject_host_key(k.key_code, k.scan_code, k.down, meta, k.repeat);
        },
        [](std::u16string typed) { bridge::commit_text(std::move(typed)); },
        [](backend::Composition c) { bridge::compose_text(std::move(c.text), c.caret, c.target_start, c.target_end); },
        [](const std::string& overlay) { bridge::set_host_keyboard(overlay); },
        [](bridge::HostDrag step, float x, float y, bridge::HostClip clip) { bridge::host_drag(step, x, y, std::move(clip)); }});
    bridge::set_host_mouse([weak = std::weak_ptr(screen)](int32_t icon) {
      if (auto window = weak.lock()) window->set_pointer_icon(icon);
    });
    bridge::set_host_input_method([weak = std::weak_ptr(screen)](const bridge::HostEditor& editor) {
      if (auto window = weak.lock()) window->set_editor(editor);
    });
  }
  if (screen) {
    bridge::hello::set_owner_window([weak = std::weak_ptr(screen)]() -> void* {
      auto window = weak.lock();
      return window ? window->handle() : nullptr;
    });
  }
  if (input_steps && !screen && backend::uses_mouse(*input_steps)) {
    bridge::set_host_mouse([](int32_t icon) { err("pointeur de la souris : " + std::to_string(icon)); });
  }
  if (input_steps && !screen && std::any_of(input_steps->begin(), input_steps->end(), [](const backend::InputStep& s) {
        return s.kind == backend::InputStep::Kind::kCommit || s.kind == backend::InputStep::Kind::kCompose;
      })) {
    bridge::set_host_input_method([](const bridge::HostEditor& editor) {
      const auto area = [](const bridge::HostEditor::Area& at) {
        return std::to_string(std::lround(at.left)) + "," + std::to_string(std::lround(at.top)) + " " +
               std::to_string(std::lround(at.right)) + "," + std::to_string(std::lround(at.bottom));
      };
      std::string line = !editor.active ? "aucun éditeur" : editor.composes ? "éditeur" : "éditeur sans composition";
      if (editor.caret) line += ", curseur " + area(*editor.caret);
      for (const auto& c : editor.composed) line += " ; " + area(c);
      err("méthode d'entrée : " + line);
    });
  }
  // One clipboard for the device and the PC: that of Windows with the window, that of the script's `copy` steps.
  if (input_steps && std::any_of(input_steps->begin(), input_steps->end(), [](const backend::InputStep& s) {
        return s.kind == backend::InputStep::Kind::kCopy;
      })) {
    backend::share_script_clipboard([](const bridge::HostClip& copied) {
      if (copied.files.empty()) return err("presse-papiers du PC : « " + text::utf16_to_utf8(copied.text) + " »");
      const std::vector<uint8_t>& picture = copied.files[0].bytes;
      bridge::DecodedPng png;
      err("presse-papiers du PC : " + (bridge::decode_png_pixels(picture.data(), picture.size(), png)
              ? "image PNG de " + std::to_string(png.width) + "x" + std::to_string(png.height)
              : "image de " + std::to_string(picture.size()) + " octets"));
    });
  } else if (screen) {
    bridge::set_host_clipboard(screen->share_clipboard(bridge::host_clipboard_changed));
  }
  // Notifications shown by Windows: with the window, or asked for (--host-notifications).
  bridge::enable_host_notifications(screen != nullptr || a.has("--host-notifications"));
  auto frames = std::make_shared<FrameCounter>();
  if (a.has("--frame-out") || screen || input_steps) {
    if (a.has("--frame-out")) g_frame_file = new FrameFile(path_from_utf8(a.get("--frame-out")));
    // Frames are composed on the thread that presents them, several at once when two processes'
    // changes arrive together: a frame composed before another one may reach here after it. The
    // file and the window keep the latest frame (by its number), not the last one to arrive.
    // The threads that present also carry the applications' system calls: nothing slow here.
    auto shown = std::make_shared<std::pair<std::mutex, int64_t>>();
    bridge::set_frame_listener([window = screen, frames, shown](const bridge::PostedFrame& f) {
      if (g_frame_file) g_frame_file->put(f);
      {
        std::lock_guard<std::mutex> guard(shown->first);
        if (f.frame_number > shown->second) {
          shown->second = f.frame_number;
          if (window && f.pixels) window->present(f.width, f.height, f.pixels->data());
        }
      }
      {
        std::lock_guard<std::mutex> guard(frames->lock);
        frames->count++;
        if (f.frame_number > frames->latest.frame_number) frames->latest = f;
      }
      frames->posted.notify_all();
    });
  }
  // Sound: the host's default device, or with --audio-summary none and a summary at the end.
  bridge::audio::configure_output({a.has("--audio-summary")});
  if (a.has("--trace-input")) {
    bridge::set_input_finished_listener([](const bridge::InputFinished& r) {
      std::string outcome = r.dropped ? "abandonné (" + r.reason + ")" : r.handled ? "traité" : "non traité";
      out("entrée : " + bridge::describe_input_event(r.event) + " → " + outcome + "\n");
    });
  }
  if (input_steps) start_input_script(std::move(*input_steps), frames);
  vfs::LayoutOptions lo;
  auto application_layout = [&] {
    lo.package = app.package;
    lo.app_files["base.apk"] = app.bytes;
    lo.native_libs = app.native_libs;
    lo.native_abi_dir = app.native_abi_dir;
    set_launched_apk(a, lo);
    // Who sees every application's own directory of the shared storage: the first process when
    // it is system_server only, and the providers of that storage.
    static const std::set<std::string> kStorageProviders = {
        "com.android.providers.media.module", "com.google.android.providers.media.module", "com.android.externalstorage"};
    lo.all_app_storage = is_system_server || kStorageProviders.count(app.package) > 0;
  };
  if (!boot.dex.empty()) {
    std::string bcp;
    for (const auto& p : boot.device_paths) bcp += (bcp.empty() ? "" : ":") + p;
    bridge::libcore_config().boot_class_path = bcp;
    // Prepared: as zygote, whose system class loader has no application (PathClassLoader of ".").
    bridge::libcore_config().class_path = prepared ? "." : "/data/app/" + app.package + "/base.apk";
    // File system of the process (ADR-005).
    try {
      fs::path bcp_dir = path_from_utf8(a.get("--bootclasspath"));
      if (a.has("--system-image")) {
        image::OpenedImage img = image::open_image(path_from_utf8(a.get("--system-image")));
        lo.system = std::make_shared<image::SystemImage>(image::open_filesystem(img.source));
        lo.apex_cache = apex_cache(a);
      } else if (fs::is_directory(bcp_dir)) {
        lo.base_dir = bcp_dir;  // the extracted boot class path, read-only
      }
      lo.data_root = data_root(a);
      auto& v = bridge::libcore_config().vfs;
      if (prepared) {
        v = vfs::make_device_vfs(lo);
      } else {
        application_layout();
        v = vfs::make_android_vfs(lo);
        log::info("vfs", "données de l'application : " + path_utf8(lo.data_root));
      }
      for (const HostApp& own : kHostApps) {
        const fs::path apk = host_app_file(a, own);
        if (!apk.empty()) v->mount(own.directory(), vfs::host_files_mount({{own.name + ".apk", apk}}));
      }
      // --push <host file>=<device path>: a file put on the device before the start, as
      // `adb push` (a document for the application to open, in /sdcard).
      for (const std::string& spec : a.pushes) {
        size_t eq = spec.rfind('=');
        if (eq == std::string::npos || eq == 0 || eq + 1 >= spec.size()) {
          err("--push : <fichier de l'hôte>=<chemin de l'appareil> attendu");
          return kUsage;
        }
        std::vector<uint8_t> bytes = read_file(path_from_utf8(spec.substr(0, eq)), 512u << 20);
        std::string device = spec.substr(eq + 1);
        for (size_t slash = device.find('/', 1); slash != std::string::npos; slash = device.find('/', slash + 1)) {
          try {
            v->mkdir(device.substr(0, slash), 0771);
          } catch (const vfs::VfsError&) {  // already there, or a mount point
          }
        }
        v->write_file(device, bytes);
      }
      auto& cfg = bridge::libcore_config();
      cfg.process_name = a.get("--process");
      // ADR-011: one Windows process per android:process unless --single-process (--processes,
      // the option before it became the default, is still accepted).
      cfg.processes = !a.has("--single-process");
      // ADR-012 M2e: a system_server of its own by default; --app-in-system-server keeps the
      // application's main process in the first one (the mode before), as --single-process does.
      // --system-server, the option before it became the default, is still accepted.
      if (a.has("--system-server") && a.has("--app-in-system-server")) {
        err("--system-server et --app-in-system-server s'excluent");
        return kUsage;
      }
      cfg.system_server = cfg.processes && !a.has("--app-in-system-server");
      cfg.is_system_server = is_system_server;
      cfg.binder_pipe = a.get("--binder-pipe");
    } catch (const std::exception& e) {
      err("système de fichiers de l'application : " + std::string(e.what()));
      return kUsage;
    }
  }
  std::string desc = cls[0] == 'L' && cls.back() == ';' ? cls : text::java_to_descriptor(cls);
  int code = kOk;
  rt::Runtime::Scope scope(runtime, "main");
  // Java SE semantics for console programs: report and let the thread die.
  runtime.on_uncaught_exception = [&](rt::VmThread* t, rt::Handle exception) {
    std::string d = "Exception in thread \"" + t->name + "\" " + runtime.describe_throwable(exception);
    aa::log::write_standard(2, d);
    code = kAppError;
  };
  int exit_code = -1;
  // System.exit or Process.killProcess(myPid()) on any thread ends the whole process at once, as
  // exit_group does on Android: the other threads do not run on (GmsCore kills itself to apply a
  // module update while holding its module loader's write lock; a process that went on blocked
  // every service it was asked to create).
  runtime.on_exit_request = [&](int c) {
    // An application that dies of an exception (RuntimeInit's handler kills the process) is an
    // error of the application, whatever the signal.
    if (runtime.died_of_exception()) c = kAppError;
    exit_code = c;
    // Who ended it, as the kernel's log of a killed process would tell: the thread and its frames.
    if (rt::VmThread* t = runtime.current_thread()) {
      std::string where = "fin du processus (code " + std::to_string(c) + ") demandée par le fil « " + t->name + " »";
      for (size_t i = t->frames.size(), n = 0; i-- > 0 && n < 12; ++n) {
        const rt::Method* m = t->frames[i].method;
        if (m && m->owner) where += "\n    at " + m->owner->descriptor + "->" + m->name;
      }
      log::warn("process", where);
    }
    end_process(c);
  };
  try {
    bridge::start_libcore(runtime);  // no-op without a boot class path
    bool framework = std::find(boot.device_paths.begin(), boot.device_paths.end(),
                               "/system/framework/framework.jar") != boot.device_paths.end();
    // What app_process does before any main (RuntimeInit.main, and zygoteInit in an application):
    // the types of files by their extension (MimeMap), then the time zone from the properties, http.agent,
    // java.util.logging to the log, the handler of uncaught exceptions, the tags of sockets.
    if (framework) {
      for (const char* init : {"preForkInit", "commonInit"}) {
        runtime.call_static("Lcom/android/internal/os/RuntimeInit;", init, "()V");
      }
    }
    // AnyAndroid's local system services (ADR-006), for the application at
    // the class path; they need the framework (not with --libcore-only).
    // A child process (ADR-011) uses the system services of its parent, the first process.
    if (host_dex && framework && !prepared && !a.has("--process") && runtime.lookup_class("Laa/host/SystemServer;")) {
      rt::Handle apk_path = runtime.new_string_utf8(bridge::libcore_config().class_path);
      runtime.call_static("Laa/host/SystemServer;", "start", "(Ljava/lang/String;)V", {apk_path});
    }
    if (prepared) {
      // As Zygote.usapMain: ready, then told who it is, then specialized.
      runtime.call_static("Laa/host/ChildProcess;", "prepareAhead", "()V");
      log::debug("process", "processus préparé");
      bridge::ProcessIdentity identity;
      if (!bridge::await_identity(runtime, identity)) end_process(0);  // the first process has ended
      if (!load_exec_app(a, identity.apk, identity.uid, app)) end_process(kUsage);
      for (const auto* d : app.dex_files) runtime.add_dex(d);
      host.set_package_name(app.package);
      application_layout();
      vfs::mount_application(*bridge::libcore_config().vfs, lo);
      log::info("vfs", "données de l'application : " + path_utf8(lo.data_root));
      bridge::libcore_config().process_name = identity.name;
      bridge::libcore_config().child_apk = identity.apk;
    }
    rt::Class* c = runtime.find_class(desc);
    runtime.ensure_initialized(c);
    rt::Method* main = runtime.find_static(c, "main", "([Ljava/lang/String;)V");
    if (!main) {
      err("pas de méthode public static void main(String[]) dans " + c->java_name());
      return kUsage;
    }
    std::vector<std::string> args(a.positional.begin() + (prepared ? 1 : 2), a.positional.end());
    rt::Handle arr = runtime.new_array("[Ljava/lang/String;", int32_t(args.size()));
    for (size_t i = 0; i < args.size(); ++i) {
      rt::Handle s = runtime.new_string_utf8(args[i]);
      std::memcpy(&runtime.array(arr, "args").data[i * 4], &s, 4);
    }
    uint32_t argv[1] = {arr};
    runtime.invoke(main, argv, 1);
    host.run_tasks();
    // Like the JVM, wait for the non-daemon threads before exiting.
    runtime.wait_for_non_daemon_threads();
  } catch (const rt::JavaThrow& t) {
    code = kAppError;
    try {
      runtime.dispatch_uncaught_exception(runtime.current_thread(), t.exception);
    } catch (const rt::ExitRequest&) {
      // The handler ends the process, which is what comes next.
    } catch (const rt::JavaThrow& in_handler) {
      err("exception dans le gestionnaire d'exceptions : " + runtime.describe_throwable(in_handler.exception));
    }
  } catch (const rt::ExitRequest& e) {
    code = e.code;
  }
  if (exit_code >= 0) code = exit_code;
  print_audio_summary();
  report_runtime(runtime);
  if (a.has("--profile")) report_profile(runtime);
  end_process(code);
}

const char* type_label(image::FileType t) {
  switch (t) {
    case image::FileType::kRegular: return "-";
    case image::FileType::kDirectory: return "d";
    case image::FileType::kSymlink: return "l";
    default: return "?";
  }
}

// `image probe`: the colour of pixels of a PNG (a frame of `exec --frame-out`),
// read by the bridge's PNG decoder. One line per point, "x,y,#RRGGBB"
// (#AARRGGBB when not opaque): the form the e2e tests compare.
int cmd_image_probe(const Args& a) {
  if (a.positional.size() < 3) {
    err("usage : anyandroid image probe <fichier.png> <x>,<y>...");
    return kUsage;
  }
  const std::string& file = a.positional[1];
  bridge::DecodedPng png;
  try {
    auto data = read_file(path_from_utf8(file), 1ull << 30);
    if (!bridge::decode_png_pixels(data.data(), data.size(), png)) {
      err("PNG illisible : " + file);
      return kUsage;
    }
  } catch (const std::exception& e) {
    err(e.what());
    return kUsage;
  }
  for (size_t i = 2; i < a.positional.size(); ++i) {
    const std::string& point = a.positional[i];
    const char* end = point.data() + point.size();
    uint32_t x = 0, y = 0;
    auto [comma, ex] = std::from_chars(point.data(), end, x);
    bool ok = ex == std::errc() && comma != end && *comma == ',';
    if (ok) {
      auto [last, ey] = std::from_chars(comma + 1, end, y);
      ok = ey == std::errc() && last == end;
    }
    if (!ok) {
      err("point invalide (x,y attendu) : " + point);
      return kUsage;
    }
    if (x >= png.width || y >= png.height) {
      err("point hors de l'image (" + std::to_string(png.width) + "x" + std::to_string(png.height) + ") : " + point);
      return kUsage;
    }
    uint32_t color = png.pixels[size_t(y) * png.width + x];
    char hex[16];
    if ((color >> 24) == 0xFF) {
      std::snprintf(hex, sizeof(hex), "#%06X", unsigned(color & 0xFFFFFF));
    } else {
      std::snprintf(hex, sizeof(hex), "#%08X", unsigned(color));
    }
    out(std::to_string(x) + "," + std::to_string(y) + "," + hex + "\n");
  }
  return kOk;
}

int cmd_image(const Args& a) {
  if (a.positional.size() < 2) {
    usage();
    return kUsage;
  }
  const std::string& sub = a.positional[0];
  if (sub == "probe") return cmd_image_probe(a);
  const std::string& file = a.positional[1];
  if (text::ends_with(file, ".zip")) {
    err("archive ZIP : décompressez d'abord l'image (par exemple `tar -xf " + file + " system.img`)");
    return kUsage;
  }
  try {
    image::OpenedImage img = image::open_image(path_from_utf8(file), a.get("--partition"));
    std::string fs_kind = image::detect_filesystem(*img.source);
    if (sub == "info") {
      std::string layers;
      for (const auto& l : img.layers) layers += l + " → ";
      out("Image : " + file + "\n");
      out("Format : " + layers + (fs_kind.empty() ? "inconnu" : fs_kind) + " (" + std::to_string(img.source->size()) +
          " octets)\n");
      if (fs_kind.empty()) return kOk;
      image::SystemImage sys(image::open_filesystem(img.source));
      for (const char* key : {"ro.system.build.fingerprint", "ro.system.build.version.release",
                              "ro.system.build.version.sdk", "ro.build.version.codename", "ro.system.build.type"}) {
        std::string v = sys.prop(key);
        if (!v.empty()) out(std::string("  ") + key + " = " + v + "\n");
      }
      size_t apex = 0;
      for (const auto& e : sys.apex_entries()) apex += !e.name.empty();
      out("  APEX dans /system/apex : " + std::to_string(apex) + "\n");
      return kOk;
    }
    if (fs_kind.empty()) {
      err("système de fichiers non reconnu dans " + file);
      return kUsage;
    }
    auto fsys = image::open_filesystem(img.source);
    if (sub == "ls") {
      std::string dir = a.positional.size() > 2 ? a.positional[2] : "/";
      auto entries = fsys->list(dir);
      std::sort(entries.begin(), entries.end(), [](const auto& x, const auto& y) { return x.name < y.name; });
      for (const auto& e : entries) {
        image::Stat st = fsys->stat_inode(e.inode);
        std::string line = std::string(type_label(st.type)) + " " + std::to_string(st.size);
        line.resize(std::max<size_t>(line.size(), 14), ' ');
        line += " " + e.name;
        if (st.type == image::FileType::kSymlink) line += " -> " + text::printable(fsys->read_link(e.inode));
        out(line + "\n");
      }
      return kOk;
    }
    if (sub == "cat") {
      if (a.positional.size() < 3 || !a.has("--output")) {
        err("usage : anyandroid image cat <image> <chemin> --output <fichier>");
        return kUsage;
      }
      auto data = read_device_file(std::move(fsys), a.positional[2]);
      write_file(path_from_utf8(a.get("--output")), data);
      out(std::to_string(data.size()) + " octets écrits dans " + a.get("--output") + "\n");
      return kOk;
    }
    if (sub == "bootclasspath") {
      if (!a.has("--output")) {
        err("--output <dossier> est requis (hors du dépôt : ces fichiers ne doivent pas être redistribués)");
        return kUsage;
      }
      image::SystemImage sys(std::move(fsys));
      auto result = image::extract_boot_classpath(sys, path_from_utf8(a.get("--output")));
      for (const auto& [k, v] : result.props) out(k + " = " + v + "\n");
      uint64_t total = 0;
      out("Chemin de classes d'amorçage (" + std::to_string(result.jars.size()) + " archives) :\n");
      for (const auto& j : result.jars) {
        out("  " + j.device_path + "  (" + std::to_string(j.size) + " octets, " + j.origin + ")\n");
        total += j.size;
      }
      for (const auto& d : result.data) total += d.size;
      out("Données : " + std::to_string(result.data.size()) + " fichiers ; total extrait : " + std::to_string(total) +
          " octets\n");
      for (const auto& w : result.warnings) log::warn("image", w);
      out("Liste écrite dans " + path_utf8(path_from_utf8(a.get("--output")) / "bootclasspath.txt") + "\n");
      return result.jars.empty() ? kAppError : kOk;
    }
    err("sous-commande image inconnue : " + sub);
    return kUsage;
  } catch (const FormatError& e) {
    err("image invalide : " + std::string(e.what()));
    return kUsage;
  } catch (const std::exception& e) {
    err(e.what());
    return kUsage;
  }
}

// Native methods that Android 17 declares but does not implement: no JNI
// function in libcore (ojluni/src/main/native, luni/src/main/native) nor in
// ART (runtime/native) at android-17.0.0_r1, so calling them fails on a
// device too (UnsatisfiedLinkError).
bool absent_on_android(std::string_view cls, std::string_view method) {
  static const std::set<std::string, std::less<>> absent = {
      "Ldalvik/system/NativeStart;->main([Ljava/lang/String;)V",
      "Ldalvik/system/NativeStart;->run()V",
      "Ljava/lang/Package;->getSystemPackage0(Ljava/lang/String;)Ljava/lang/String;",
      "Ljava/lang/Package;->getSystemPackages0()[Ljava/lang/String;",
      "Ljava/util/TimeZone;->getSystemTimeZoneID(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
      "Ljava/util/TimeZone;->getSystemGMTOffsetID()Ljava/lang/String;",
      "Ljava/util/jar/JarFile;->getMetaInfEntryNames()[Ljava/lang/String;",
  };
  return absent.count(std::string(cls) + "->" + std::string(method)) != 0;
}

// Coverage of the native methods of a boot class path by AnyAndroid.
int cmd_libcore(const Args& a) {
  if (a.positional.empty() || a.positional[0] != "natives" || !a.has("--bootclasspath")) {
    err("usage : anyandroid libcore natives --bootclasspath <dossier|archives> [--all]");
    return kUsage;
  }
  image::LoadedBootClassPath boot;
  try {
    boot = image::load_boot_classpath(a.get("--bootclasspath"), a.has("--libcore-only"));
  } catch (const std::exception& e) {
    err("chemin de classes d'amorçage illisible : " + std::string(e.what()));
    return kUsage;
  }
  StaticRegistry reg;
  size_t total = 0, bound = 0, core = 0;
  std::map<std::string, std::vector<std::string>> missing;  // class -> methods
  std::vector<std::string> absent, unreachable;
  // Users, in the boot class path, of the members of the VM core classes:
  // the callers of their methods and the readers and writers of their fields.
  // Those classes are AnyAndroid's, completed by their libcore bytecode: a
  // private native whose every caller is a method the core replaces never runs.
  std::map<std::string, std::set<std::string>> callers;
  // Members the libcore bytecode of the VM core classes declares, merged at
  // run time (Runtime::merge_boot_bytecode): methods and static fields.
  std::set<std::string> merged;
  std::map<std::string, uint32_t> core_access;  // methods of the VM core classes -> access flags
  auto method_ref = [](const dex::DexFile& d, uint32_t idx) {
    const dex::MethodId& mid = d.method(idx);
    return d.type_descriptor(mid.class_idx) + "->" + d.string(mid.name_idx) + d.proto_signature(mid.proto_idx);
  };
  auto field_ref = [](const dex::DexFile& d, uint32_t idx) {
    const dex::FieldId& fid = d.field(idx);
    return d.type_descriptor(fid.class_idx) + "->" + d.string(fid.name_idx) + ":" + d.type_descriptor(fid.type_idx);
  };
  for (const auto& d : boot.dex) {
    for (uint32_t c = 0; c < d->num_class_defs(); ++c) {
      const dex::ClassDef& def = d->class_def(c);
      dex::ClassData cd = d->class_data(def);
      if (rt::is_vm_core_class(d->type_descriptor(def.class_idx))) {
        for (const auto& f : cd.static_fields) merged.insert(field_ref(*d, f.field_idx));
        for (const auto* list : {&cd.direct_methods, &cd.virtual_methods}) {
          for (const auto& m : *list) {
            merged.insert(method_ref(*d, m.method_idx));
            core_access[method_ref(*d, m.method_idx)] = m.access_flags;
          }
        }
      }
      for (const auto* list : {&cd.direct_methods, &cd.virtual_methods}) {
        for (const auto& m : *list) {
          if (!m.code_off) continue;
          try {
            dex::CodeItem code = d->code_item(m.code_off);
            std::span<const uint16_t> insns(code.insns);
            for (uint32_t pc = 0; pc < insns.size();) {
              if (uint32_t pu = dex::payload_units(insns, pc)) {
                pc += pu;
                continue;
              }
              dex::Decoded dec = dex::decode(insns, pc);
              bool invoke = (dec.op >= 0x6e && dec.op <= 0x78 && dec.op != 0x73) || dec.op == 0xfa || dec.op == 0xfb;
              if (invoke && rt::is_vm_core_class(d->type_descriptor(d->method(dec.index).class_idx))) {
                callers[method_ref(*d, dec.index)].insert(method_ref(*d, m.method_idx));
              }
              bool field_op = dec.op >= 0x52 && dec.op <= 0x6d;  // iget... sput-short
              if (field_op && rt::is_vm_core_class(d->type_descriptor(d->field(dec.index).class_idx))) {
                callers[field_ref(*d, dec.index)].insert(method_ref(*d, m.method_idx));
              }
              pc += dec.units;
            }
          } catch (const FormatError&) {
          }
        }
      }
    }
  }
  // A method of a VM core class that the core itself declares: the libcore
  // bytecode of that method never runs (a method inherited from a superclass
  // of the core does not count: the class's own bytecode is merged; nor does
  // one marked bytecode_with_libcore, which gives way to that bytecode).
  auto replaced_by_core = [&](const std::string& method) {
    size_t arrow = method.find("->"), paren = method.find('(', arrow);
    std::string cls = method.substr(0, arrow);
    if (!rt::is_vm_core_class(cls)) return false;
    std::string name = method.substr(arrow + 2, paren - arrow - 2), sig = method.substr(paren);
    if (const rt::NativeBinding* b = reg.registry.binding(cls, name, sig); b && b->replaces_bytecode) return true;
    auto l = reg.registry.lookup_method(cls, name, sig);
    return l.method && !l.method->bytecode_with_libcore && l.declaring && l.declaring->descriptor == cls;
  };
  // A method that never runs: replaced by the core, or private or
  // package-private in a VM core class (applications cannot call it) with
  // only such methods as callers in the boot class path. The serialization
  // hooks, which ObjectStreamClass calls by reflection, always run.
  auto serialization_hook = [](const std::string& method) {
    size_t arrow = method.find("->");
    std::string_view m = std::string_view(method).substr(arrow + 2);
    return m == "writeObject(Ljava/io/ObjectOutputStream;)V" || m == "readObject(Ljava/io/ObjectInputStream;)V" ||
           m == "readObjectNoData()V" || m == "writeReplace()Ljava/lang/Object;" || m == "readResolve()Ljava/lang/Object;";
  };
  std::map<std::string, bool> dead_memo;
  std::function<bool(const std::string&)> dead = [&](const std::string& method) -> bool {
    if (auto it = dead_memo.find(method); it != dead_memo.end()) return it->second;
    if (replaced_by_core(method)) return dead_memo[method] = true;
    auto access = core_access.find(method);
    if (access == core_access.end() || (access->second & (dex::kAccPublic | dex::kAccProtected)) ||
        serialization_hook(method)) {
      return dead_memo[method] = false;
    }
    dead_memo[method] = true;  // a cycle of internal methods alone never runs
    bool result = true;
    if (auto it = callers.find(method); it != callers.end()) {
      for (const std::string& caller : it->second) result = result && dead(caller);
    }
    return dead_memo[method] = result;
  };
  auto live_users = [&](const std::string& member) {
    std::vector<std::string> live;
    if (auto it = callers.find(member); it != callers.end()) {
      for (const std::string& user : it->second) {
        if (!dead(user)) live.push_back(user);
      }
    }
    return live;
  };
  auto only_replaced_callers = [&](const std::string& target) { return live_users(target).empty(); };
  for (const auto& d : boot.dex) {
    size_t file_total = 0, file_bound = 0;
    for (uint32_t c = 0; c < d->num_class_defs(); ++c) {
      const dex::ClassDef& def = d->class_def(c);
      std::string desc = d->type_descriptor(def.class_idx);
      bool vm_core = rt::is_vm_core_class(desc);
      dex::ClassData cd = d->class_data(def);
      for (const auto* list : {&cd.direct_methods, &cd.virtual_methods}) {
        for (const auto& m : *list) {
          if (!(m.access_flags & dex::kAccNative)) continue;
          const dex::MethodId& mid = d->method(m.method_idx);
          std::string name = d->string(mid.name_idx), sig = d->proto_signature(mid.proto_idx);
          ++total;
          ++file_total;
          if (vm_core && reg.registry.lookup_method(desc, name, sig).method) {
            ++core;
          } else if (reg.registry.binding(desc, name, sig)) {
            ++bound;
            ++file_bound;
          } else if (vm_core && (m.access_flags & dex::kAccPrivate) && only_replaced_callers(desc + "->" + name + sig)) {
            unreachable.push_back(text::descriptor_to_java(desc) + "." + name + sig);
          } else if (absent_on_android(desc, name + sig)) {
            absent.push_back(text::descriptor_to_java(desc) + "." + name + sig);
          } else {
            missing[desc].push_back(name + sig + ((m.access_flags & dex::kAccStatic) ? "  [static]" : ""));
          }
        }
      }
    }
    out(d->location() + " : " + std::to_string(file_bound) + " / " + std::to_string(file_total) + " natives liées\n");
  }
  out("\nTotal : " + std::to_string(total) + " méthodes natives ; " + std::to_string(bound) + " liées par AnyAndroid, " +
      std::to_string(core) + " remplacées par le cœur de la VM (Object, String, Class, Thread, Throwable, réflexion), " +
      std::to_string(unreachable.size()) + " inatteignables (privées, appelées seulement par des méthodes que le cœur remplace), " +
      std::to_string(absent.size()) + " sans implémentation dans Android 17 lui-même, " +
      std::to_string(total - bound - core - unreachable.size() - absent.size()) + " manquantes.\n");
  // Members of the VM core classes that the boot class path references but
  // that exist at run time neither in the core (native layout and methods)
  // nor in the libcore bytecode merged into it (methods, static fields):
  // reaching one throws NoSuchMethodError or NoSuchFieldError. Instance
  // fields are those of the native layout only.
  auto merged_up = [&](const std::string& cls, const std::string& member) {
    for (const rt::NativeClassSpec* s = reg.registry.find(cls); s; s = s->super.empty() ? nullptr : reg.registry.find(s->super)) {
      if (merged.count(s->descriptor + "->" + member)) return true;
    }
    return merged.count(cls + "->" + member) > 0;
  };
  std::map<std::string, std::vector<std::string>> core_missing;  // member -> users not replaced by the core
  size_t core_unused = 0;
  auto note_missing = [&](const std::string& ref) {
    std::vector<std::string> live = live_users(ref);
    if (live.empty()) {
      ++core_unused;
    } else {
      core_missing[ref] = std::move(live);
    }
  };
  for (const auto& d : boot.dex) {
    for (uint32_t i = 0; i < d->num_methods(); ++i) {
      const dex::MethodId& mid = d->method(i);
      const std::string& cls = d->type_descriptor(mid.class_idx);
      if (!rt::is_vm_core_class(cls)) continue;
      std::string member = d->string(mid.name_idx) + d->proto_signature(mid.proto_idx);
      std::string ref = cls + "->" + member;
      if (core_missing.count(ref) || reg.registry.lookup_method(cls, d->string(mid.name_idx), d->proto_signature(mid.proto_idx)).method ||
          merged_up(cls, member)) {
        continue;
      }
      note_missing(ref);
    }
    for (uint32_t i = 0; i < d->num_fields(); ++i) {
      const dex::FieldId& fid = d->field(i);
      const std::string& cls = d->type_descriptor(fid.class_idx);
      if (!rt::is_vm_core_class(cls)) continue;
      const std::string& name = d->string(fid.name_idx);
      const std::string& type = d->type_descriptor(fid.type_idx);
      std::string ref = cls + "->" + name + ":" + type;
      bool found = core_missing.count(ref) || reg.registry.lookup_field(cls, name, type).field != nullptr ||
                   merged_up(cls, name + ":" + type);
      for (const rt::NativeClassSpec* s = reg.registry.find(cls); s && !found; s = s->super.empty() ? nullptr : reg.registry.find(s->super)) {
        for (const auto& f : s->instance_fields) found |= f.name == name && f.type == type;
      }
      if (!found) note_missing(ref);
    }
  }
  out("Membres du cœur de la VM absents à l'exécution (ni le cœur ni le bytecode fusionné) : " +
      std::to_string(core_missing.size() + core_unused) + ", dont " + std::to_string(core_missing.size()) +
      " utilisés par une méthode qui peut s'exécuter" + (a.has("--core") ? "" : " (--core pour la liste)") + "\n");
  if (a.has("--core")) {
    for (const auto& [m, users] : core_missing) {
      out("  " + m + "\n");
      for (size_t i = 0; i < users.size() && i < 3; ++i) out("      par " + users[i] + "\n");
      if (users.size() > 3) out("      (+" + std::to_string(users.size() - 3) + ")\n");
    }
  }
  if (a.has("--orphans")) {
    // The other way round: bindings of a boot class path class that match none
    // of its natives (a signature that does not exist, or a method that is not
    // native and that the binding does not replace): the runtime never calls them.
    std::map<std::string, std::map<std::string, bool>, std::less<>> declared;  // class -> name+sig -> native
    for (const auto& d : boot.dex) {
      for (uint32_t c = 0; c < d->num_class_defs(); ++c) {
        const dex::ClassDef& def = d->class_def(c);
        auto& methods = declared[d->type_descriptor(def.class_idx)];
        dex::ClassData cd = d->class_data(def);
        for (const auto* list : {&cd.direct_methods, &cd.virtual_methods}) {
          for (const auto& m : *list) {
            const dex::MethodId& mid = d->method(m.method_idx);
            methods[d->string(mid.name_idx) + d->proto_signature(mid.proto_idx)] = (m.access_flags & dex::kAccNative) != 0;
          }
        }
      }
    }
    std::vector<std::string> orphans;
    for (const auto& [key, b] : reg.registry.bindings()) {
      size_t arrow = key.find("->");
      if (arrow == std::string::npos) continue;
      auto cls = declared.find(std::string_view(key).substr(0, arrow));
      if (cls == declared.end()) continue;  // not a boot class path class
      auto m = cls->second.find(key.substr(arrow + 2));
      if (m == cls->second.end()) {
        orphans.push_back(key + "  (absente de la classe)");
      } else if (!m->second && !b.replaces_bytecode) {
        orphans.push_back(key + "  (méthode non native, jamais appelée)");
      }
    }
    out("\nLiaisons sans méthode native correspondante : " + std::to_string(orphans.size()) + "\n");
    for (const auto& o : orphans) out("  " + o + "\n");
  }
  std::vector<std::pair<std::string, std::vector<std::string>>> by_size(missing.begin(), missing.end());
  std::stable_sort(by_size.begin(), by_size.end(), [](const auto& x, const auto& y) { return x.second.size() > y.second.size(); });
  size_t limit = a.has("--all") ? by_size.size() : std::min<size_t>(by_size.size(), 40);
  if (limit) out("\nNatives manquantes par classe" + std::string(a.has("--all") ? "" : " (40 premières, --all pour tout)") + " :\n");
  for (size_t i = 0; i < limit; ++i) {
    const auto& [cls, methods] = by_size[i];
    out("  " + text::descriptor_to_java(cls) + " (" + std::to_string(methods.size()) + ")\n");
    if (a.has("--all")) {
      for (const auto& m : methods) out("      " + m + "\n");
    }
  }
  if (a.has("--all") && !unreachable.empty()) {
    out("\nNatives inatteignables (classes du cœur de la VM, appelants remplacés) :\n");
    for (const auto& m : unreachable) out("  " + m + "\n");
  }
  if (a.has("--all") && !absent.empty()) {
    out("\nNatives sans implémentation dans Android 17 (ni libcore ni ART) :\n");
    for (const auto& m : absent) out("  " + m + "\n");
  }
  return kOk;
}

std::string describe_value(const res::AssetManager& am, uint8_t type, uint32_t data, int32_t cookie) {
  char hex[16];
  std::snprintf(hex, sizeof(hex), "0x%08x", data);
  switch (type) {
    case res::kTypeNull: return data == res::kDataNullEmpty ? "@empty" : "@null";
    case res::kTypeReference:
    case res::kTypeAttribute: {
      auto n = am.resource_name(data);
      return std::string(type == res::kTypeReference ? "@" : "?") +
             (n ? text::utf16_to_utf8(n->package + u":" + n->type + u"/" + n->entry) : std::string(hex));
    }
    case res::kTypeString: {
      auto pool = am.string_pool(cookie);
      auto s8 = pool ? pool->string8(data) : std::nullopt;
      return s8 ? "\"" + *s8 + "\"" : "chaîne #" + std::to_string(data);
    }
    case res::kTypeIntBoolean: return data ? "true" : "false";
    case res::kTypeFirstInt: return std::to_string(int32_t(data));
    default:
      if (type >= 0x1c && type <= 0x1f) {
        std::snprintf(hex, sizeof(hex), "#%08x", data);
        return hex;
      }
      return "type " + std::to_string(type) + " " + hex;
  }
}

int cmd_resources(const Args& a) {
  if (a.positional.empty()) {
    usage();
    return kUsage;
  }
  try {
    std::vector<std::shared_ptr<res::ApkAssets>> apks;
    for (size_t i = 0; i < a.positional.size(); ++i) {
      auto bytes = read_file(path_from_utf8(a.positional[i]), 1ull << 30);
      apks.push_back(res::ApkAssets::load_apk(a.positional[i], std::move(bytes), i == 0 ? uint32_t(res::ApkAssets::kSystem) : 0u));
    }
    res::AssetManager am;
    am.set_apk_assets(apks);
    am.set_configurations({device_config(a.get("--locale", "en-US"), uint16_t(std::stoi(a.get("--density", "420"))))});

    for (const auto& apk : apks) {
      out(apk->path() + "\n");
      if (!apk->table()) {
        out("  (sans resources.arsc)\n");
        continue;
      }
      for (const auto& p : apk->table()->packages()) {
        size_t entries = 0, variants = 0;
        for (const auto& g : p->types) {
          entries += g.spec_flags.size();
          variants += g.variants.size();
        }
        char id[8];
        std::snprintf(id, sizeof(id), "0x%02x", p->id);
        out(std::string("  paquet ") + id + " " + text::utf16_to_utf8(p->name) + " : " + std::to_string(p->types.size()) +
            " types, " + std::to_string(entries) + " entrées, " + std::to_string(variants) + " variantes\n");
      }
    }
    if (a.has("--locales")) {
      auto locales = am.locales(false);
      out("Langues (" + std::to_string(locales.size()) + ") :");
      for (const auto& l : locales) out(" " + l);
      out("\n");
    }
    if (a.has("--get")) {
      std::string what = a.get("--get");
      uint32_t id = text::starts_with(what, "0x") ? uint32_t(std::stoul(what, nullptr, 16)) : am.resource_id(what, "", "android");
      if (id == 0) {
        err("ressource inconnue : " + what);
        return kUsage;
      }
      char hex[16];
      std::snprintf(hex, sizeof(hex), "0x%08x", id);
      auto name = am.resource_name(id);
      out(std::string(hex) + " " + (name ? text::utf16_to_utf8(name->package + u":" + name->type + u"/" + name->entry) : "?") +
          "\n");
      if (auto bag = am.get_bag(id)) {
        out("  bag (" + std::to_string(bag->entries.size()) + " entrées" +
            (bag->parent ? ", parent " + describe_value(am, res::kTypeReference, bag->parent, -1) : std::string()) + ")\n");
        for (const auto& e : bag->entries) {
          auto key = am.resource_name(e.key);
          std::string k = key ? text::utf16_to_utf8(key->entry) : std::to_string(e.key);
          out("    " + k + " = " + describe_value(am, e.value.type, e.value.data, e.cookie) + "\n");
        }
      } else if (auto v = am.get_resource(id, false)) {
        res::SelectedValue resolved = *v;
        am.resolve_reference(resolved);
        out("  valeur : " + describe_value(am, v->type, v->data, v->cookie));
        if (resolved.type != v->type || resolved.data != v->data) {
          out(" -> " + describe_value(am, resolved.type, resolved.data, resolved.cookie));
        }
        out("\n");
      } else {
        out("  aucune valeur pour cette configuration\n");
      }
    }
    return kOk;
  } catch (const std::exception& e) {
    err(std::string("ressources illisibles : ") + e.what());
    return kUsage;
  }
}

// native load: dlopen of each x86_64 library of APKs or files (G4), on the bionic shims, as
// System.loadLibrary would load them (dependencies by name among the same libraries).
int cmd_native(const Args& a) {
  if (a.positional.size() < 2 || a.positional[0] != "load") {
    err("usage : anyandroid native load <fichier.apk|fichier.so>... [--lib <nom.so>[,...]]");
    return kUsage;
  }
  std::map<std::string, std::vector<uint8_t>> libs;  // file name -> bytes
  try {
    for (size_t i = 1; i < a.positional.size(); ++i) {
      const std::string& file = a.positional[i];
      auto bytes = read_file(path_from_utf8(file), 512u << 20);
      if (bytes.size() >= 4 && std::memcmp(bytes.data(), "\x7f" "ELF", 4) == 0) {
        libs[file.substr(file.find_last_of("/\\") + 1)] = std::move(bytes);
        continue;
      }
      auto apk = apk::load_apk_bytes(std::move(bytes), path_from_utf8(file));
      for (const auto& lib : apk->native_libs) {
        std::string name = lib.path.substr(lib.path.rfind('/') + 1);
        if (lib.abi == "x86_64" && lib.path == "lib/x86_64/" + name && apk->zip) libs[name] = apk->zip->read(lib.path);
      }
    }
  } catch (const std::exception& e) {
    err("fichier illisible : " + std::string(e.what()));
    return kUsage;
  }
  std::vector<std::string> order;
  for (const auto& w : text::split(a.get("--lib"), ',')) {
    if (!w.empty()) order.emplace_back(w);
  }
  if (order.empty()) {
    for (const auto& [name, bytes] : libs) order.push_back(name);
  }
  if (order.empty()) {
    err("aucune bibliothèque x86_64");
    return kRefused;
  }
  auto vfs = std::make_shared<vfs::Vfs>();
  vfs->mount("/dev", vfs::dev_mount());
  elf::Linker linker(
      [&](const std::string& name) {
        auto it = libs.find(name.substr(name.find_last_of('/') + 1));
        return it == libs.end() ? std::vector<uint8_t>{} : it->second;
      },
      [](std::string_view sym) { return bionic::lookup(sym); },
      [](std::string_view name) { return bionic::is_system_library(name); });
  bionic::Process p;
  p.vfs = vfs.get();
  p.linker = &linker;
  p.symbols = &bridge::platform_symbol;
  bionic::attach(std::move(p));
  int failed = 0;
  for (const std::string& name : order) {
    out(name + " : ");
    std::fflush(stdout);
    try {
      elf::Library& lib = linker.load(name);
      out("chargée (" + std::to_string(lib.size() / 1024) + " Kio, " + std::to_string(lib.needed().size()) +
          " dépendances)\n");
    } catch (const elf::LoadError& e) {
      out(std::string("échec : ") + e.what() + "\n");
      if (e.missing.size() > 1) {
        out("  " + std::to_string(e.missing.size()) + " symboles manquants :");
        for (const std::string& symbol : e.missing) out(" " + symbol);
        out("\n");
      }
      ++failed;
    }
  }
  // --call: an int(void) function of the first library, run on this thread (attached).
  if (!failed && a.has("--call")) {
    std::string sym = a.get("--call");
    elf::Library* first = linker.find_loaded(order.front());
    void* f = first ? linker.symbol(*first, sym) : nullptr;
    if (!f) {
      err("symbole introuvable : " + sym);
      return kAppError;
    }
    elf::attach_thread();
    int result = reinterpret_cast<int(AA_SYSV*)()>(f)();
    out(sym + "() = " + std::to_string(result) + "\n");
  }
  out("accès %fs corrigés : " + std::to_string(elf::patched_fs_sites()) + "\n");
  return failed ? kRefused : kOk;
}

// The strings of a block of NUL-terminated strings written as hexadecimal digits (elf-exec's
// --argv-hex and --env-hex: any bytes pass through the command line).
std::vector<std::string> hex_strings(const std::string& hex) {
  std::vector<std::string> out;
  std::string cur;
  auto digit = [](char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
  for (size_t i = 0; i + 1 < hex.size(); i += 2) {
    char c = char(digit(hex[i]) << 4 | digit(hex[i + 1]));
    if (c == 0) {
      out.push_back(std::move(cur));
      cur.clear();
    } else {
      cur += c;
    }
  }
  if (!cur.empty()) out.push_back(std::move(cur));
  return out;
}

// elf-exec (hidden, started by UNIXProcess.forkAndExec of an application's process): runs a
// dynamic executable of the device (an ELF PIE of the application, x86_64, or AArch64 by
// translation) as its own process, the way bionic's linker64 runs one after execve: the same file
// system as the application's processes (--apk, --system-image, --data-dir), its DT_NEEDED
// libraries loaded and their constructors and its own run, then its entry point, whose crtbegin
// calls __libc_init, which calls main(argc, argv, envp) and exit() with its result. Standard
// input, output and error are this process's (the pipes of its parent).
int cmd_elf_exec(const Args& a) {
  if (a.positional.empty()) {
    err("usage : anyandroid elf-exec [--apk <apk>] [--system-image <img>] --data-dir <d> <chemin> ...");
    return kUsage;
  }
  for (int fd : {0, 1, 2}) _setmode(fd, _O_BINARY);  // bytes as the program writes them, no CRLF
  const std::string path = a.positional[0];
  std::vector<std::string> argv = hex_strings(a.get("--argv-hex"));
  if (argv.empty()) argv.push_back(path);
  std::shared_ptr<vfs::Vfs> v;
  std::string lib_dir;
  try {
    vfs::LayoutOptions lo;
    if (a.has("--apk")) {
      std::vector<uint8_t> bytes = read_app_file(a, a.get("--apk"));
      auto app = std::make_shared<const std::vector<uint8_t>>(bytes);
      auto apk = apk::load_apk_bytes(std::move(bytes), path_from_utf8(a.get("--apk")));
      if (apk->manifest) lo.package = apk->manifest->package;
      lo.app_files["base.apk"] = app;
      lo.native_abi_dir = collect_native_libs({apk.get()}, lo.native_libs);
      lib_dir = "/data/app/" + lo.package + "/lib/" + lo.native_abi_dir;
    }
    fs::path bcp_dir = path_from_utf8(a.get("--bootclasspath"));
    if (a.has("--system-image")) {
      image::OpenedImage img = image::open_image(path_from_utf8(a.get("--system-image")));
      lo.system = std::make_shared<image::SystemImage>(image::open_filesystem(img.source));
      lo.apex_cache = apex_cache(a);
    } else if (!bcp_dir.empty() && fs::is_directory(bcp_dir)) {
      lo.base_dir = bcp_dir;
    }
    lo.data_root = a.has("--data-dir") ? path_from_utf8(a.get("--data-dir")) : fs::temp_directory_path() / "AnyAndroid" / "appdata";
    if (a.has("--uid")) vfs::owner_uid() = uint32_t(std::stoi(a.get("--uid")));
    set_launched_apk(a, lo);
    v = vfs::make_android_vfs(lo);
    if (a.has("--wall-clock-offset")) aa::clock::set_wall_clock_offset(std::stoll(a.get("--wall-clock-offset")));
    auto& cfg = bridge::libcore_config();
    cfg.vfs = v;
    if (a.has("--uid")) cfg.uid = std::stoi(a.get("--uid"));
    cfg.time_zone = a.get("--timezone");
    cfg.locale = a.get("--locale");
    set_child_command(a, a.get("--apk"), a.has("--apk") ? lo.package : "");  // the programs it starts itself
  } catch (const std::exception& e) {
    err("elf-exec : " + std::string(e.what()));
    return kUsage;
  }
  std::vector<uint8_t> exe;
  try {
    exe = v->read_file(path, 512u << 20);
  } catch (const vfs::VfsError&) {
    aa::log::print_error("CANNOT LINK EXECUTABLE \"%s\": unable to open file \"%s\"\n", argv[0].c_str(), path.c_str());
    return 1;
  } catch (const std::exception& e) {
    aa::log::print_error("CANNOT LINK EXECUTABLE \"%s\": %s\n", argv[0].c_str(), e.what());
    return 1;
  }
#ifdef AA_HAVE_ARM64
  arm64::install();
#endif
  // DT_NEEDED names: the executable's directory, then the application's lib directory.
  std::vector<std::string> dirs = {path.substr(0, path.rfind('/'))};
  if (!lib_dir.empty() && lib_dir != dirs[0]) dirs.push_back(lib_dir);
  elf::Linker linker(
      [&](const std::string& name) -> elf::LibraryFile {
        if (name.find('/') != std::string::npos) return bionic::library_file(*v, name);
        for (const std::string& d : dirs) {
          elf::LibraryFile file = bionic::library_file(*v, d + "/" + name);
          if (file.read) return file;
        }
        return {};
      },
      [](std::string_view sym) { return bionic::lookup(sym); },
      [](std::string_view name) { return bionic::is_system_library(name); });
  bionic::Process p;
  p.vfs = v.get();
  p.linker = &linker;
  bridge::attach_device(p);
  p.is_program = true;
  for (const std::string& kv : hex_strings(a.get("--env-hex"))) {
    size_t eq = kv.find('=');
    if (eq != std::string::npos) p.environment.emplace_back(kv.substr(0, eq), kv.substr(eq + 1));
  }
  // abort(), FORTIFY: the message, then the end a SIGABRT gives (wait status 0x80 + 6 for Java).
  p.fatal = [](const std::string& message) {
    aa::log::print_error("F/libc: %s\n", message.c_str());
    TerminateProcess(GetCurrentProcess(), bionic::kKilledBySignal | 6);
    for (;;) {
    }
  };
  bionic::attach(std::move(p));
  bionic::set_main_arguments(argv);
  struct Start {
    elf::Linker* linker;
    const std::string* path;
    const std::vector<uint8_t>* exe;
    std::string* dir;
  };
  std::vector<std::string> dirs_arg = hex_strings(a.get("--dir"));
  std::string dir = dirs_arg.empty() ? std::string() : dirs_arg[0];
  Start start{&linker, &path, &exe, &dir};
  // On a thread of its own with a main thread's stack (8 MiB, Linux's default limit).
  HANDLE thread = CreateThread(nullptr, 8u << 20, [](void* arg) -> DWORD {
    Start& s = *static_cast<Start*>(arg);
    elf::attach_thread();
    if (!s.dir->empty()) {
      using Chdir = int(AA_SYSV*)(const char*);
      reinterpret_cast<Chdir>(bionic::lookup("chdir"))(s.dir->c_str());
    }
    uintptr_t entry = 0;
    try {
      elf::Library& lib = s.linker->load(*s.path, {.program = true});
      uint64_t e_entry = 0;
      std::memcpy(&e_entry, s.exe->data() + 24, 8);
      entry = lib.base() + uintptr_t(e_entry);
    } catch (const std::exception& e) {
      aa::log::print_error("CANNOT LINK EXECUTABLE \"%s\": %s\n", s.path->c_str(), e.what());
      return 1;
    }
    reinterpret_cast<void(AA_SYSV*)()>(entry)();  // crtbegin's _start: never returns (exit)
    return 1;
  }, &start, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
  if (!thread) {
    err("elf-exec : CreateThread : erreur " + std::to_string(GetLastError()));
    return kAppError;
  }
  WaitForSingleObject(thread, INFINITE);
  DWORD code = 1;
  GetExitCodeThread(thread, &code);
  return int(code);
}

int cmd_compat(const Args& a) {
  StaticRegistry reg;
  if (a.has("--markdown")) {
    out(compat::render_api_matrix(reg.registry));
    return kOk;
  }
  std::map<rt::ApiStatus, int> totals;
  size_t classes = 0;
  for (const auto& [desc, spec] : reg.registry.classes()) {
    ++classes;
    for (const auto& m : spec->methods) totals[m.status]++;
    for (const auto& f : spec->static_fields) totals[f.status]++;
  }
  out("Classes implémentées par le pont : " + std::to_string(classes) + "\n");
  for (auto s : {rt::ApiStatus::kSupported, rt::ApiStatus::kPartial, rt::ApiStatus::kStub, rt::ApiStatus::kUnsupported}) {
    out(std::string("  ") + rt::api_status_label(s) + " : " + std::to_string(totals[s]) + "\n");
  }
  out("Détail : anyandroid compat --markdown\n");
  return kOk;
}

int dispatch(const std::vector<std::string>& argv) {
  Args a;
  if (!parse_args(argv, a)) return kUsage;
  if (a.command.empty() || a.command == "help" || a.has("--help")) {
    usage();
    return a.command.empty() ? kUsage : kOk;
  }
  if (a.command == "version") {
    out("AnyAndroid " AA_VERSION "\n");
    return kOk;
  }
  bool runs_app = a.command == "run" || a.command == "exec";
  if (!setup_logging(a, runs_app ? log::Level::Info : log::Level::Warn)) return kUsage;
  if (a.command == "inspect") return cmd_inspect(a);
  if (a.command == "run") return cmd_run(a);
  if (a.command == "exec") return cmd_exec(a);
  if (a.command == "compat") return cmd_compat(a);
  if (a.command == "gaps") return cmd_gaps(a);
  if (a.command == "image") return cmd_image(a);
  if (a.command == "libcore") return cmd_libcore(a);
  if (a.command == "resources") return cmd_resources(a);
  if (a.command == "native") return cmd_native(a);
  if (a.command == "elf-exec") return cmd_elf_exec(a);
  for (const char* planned : {"install", "list", "launch", "stop", "logs", "uninstall"}) {
    if (a.command == planned) {
      err("« " + a.command + " » est prévue en phase 5 (gestionnaire de paquets) et n'est pas encore implémentée");
      return kNotImplemented;
    }
  }
  err("commande inconnue : " + a.command);
  usage();
  return kUsage;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  SetConsoleOutputCP(CP_UTF8);
  SetConsoleCP(CP_UTF8);
  int code;
  try {
    code = dispatch(utf8_args(argc, argv));
  } catch (const std::exception& e) {
    err(std::string("erreur interne : ") + e.what());
    code = 70;
  }
  end_process(code);
}
