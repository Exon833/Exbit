// exbit --render (render_cli.h): the arguments read, the project opened in a headless main window, its mix or stems
// written by MixExporter with the choices given.
#include "ui/render_cli.h"

#include <cstdio>
#include <cstdlib>
#include <map>

#include "core/util.h"
#include "ui/autosave.h"
#include "ui/main_window.h"
#include "ui/mix_export.h"

namespace render_cli {

std::string usage() {
    return "usage: exbit --render <project.json> [-o <file or folder>] [--format wav24|wav16|wav32|flac|mp3|ogg]\n"
           "                     [--rate <Hz>] [--mono] [--dither] [--normalize off|peak|-14|-16|-23]\n"
           "                     [--tail ring|cut|wrap] [--stems] [--with-effects]\n";
}

// a wrong argument: said, with the usage; exit code 2
static int wrong(const std::string& why) {
    fprintf(stderr, "Exbit: %s\n%s", why.c_str(), usage().c_str());
    return 2;
}

int run(const std::vector<std::string>& args) {
    using namespace mix_export;
    static const std::map<std::string, int> FORMATS = {{"wav24", 0}, {"wav", 0}, {"wav16", 1}, {"wav32", 2},
                                                       {"flac", 3},  {"mp3", 4}, {"ogg", 5}};
    static const std::map<std::string, int> NORMALIZE = {{"off", 0}, {"peak", 1}, {"-14", 2}, {"-16", 3}, {"-23", 4}};
    static const std::map<std::string, Tail> TAILS = {{"ring", Tail::RingOut}, {"cut", Tail::Cut}, {"wrap", Tail::Wrap}};
    std::string project, output;
    int format = 0, normalizing = 0;
    bool stems = false;
    Options options;
    for (size_t i = 0; i < args.size(); i++) {
        const std::string& a = args[i];
        bool hasValue = i + 1 < args.size();
        auto value = [&] { return args[++i]; };
        if (a == "--help" || a == "-h") return printf("%s", usage().c_str()), 0;
        else if (a == "-o" && hasValue) output = value();
        else if (a == "--format" && hasValue) {
            auto it = FORMATS.find(util::lower(value()));
            if (it == FORMATS.end()) return wrong("unknown format \"" + args[i] + "\"");
            format = it->second;
        } else if (a == "--normalize" && hasValue) {
            auto it = NORMALIZE.find(util::lower(value()));
            if (it == NORMALIZE.end()) return wrong("unknown normalizing \"" + args[i] + "\"");
            normalizing = it->second;
        } else if (a == "--tail" && hasValue) {
            auto it = TAILS.find(util::lower(value()));
            if (it == TAILS.end()) return wrong("unknown tail \"" + args[i] + "\"");
            options.tail = it->second;
        } else if (a == "--rate" && hasValue) {
            options.sampleRate = std::atoi(value().c_str());
            if (options.sampleRate < 8000 || options.sampleRate > 384000) return wrong("no such sample rate: " + args[i]);
        } else if (a == "--mono") options.mono = true;
        else if (a == "--dither") options.dither = true;
        else if (a == "--stems") stems = true;
        else if (a == "--with-effects") options.withEffects = true;
        else if (project.empty() && !a.empty() && a[0] != '-') project = a;
        else return wrong("unknown argument \"" + a + "\"");
    }
    if (project.empty()) return wrong("no project to render");
    if (!util::fileExists(project)) {
        fprintf(stderr, "Exbit: there is no project %s\n", project.c_str());
        return 1;
    }
    util::debugf("render: %s to %s (format %d, normalize %d, stems %d)\n", project.c_str(), output.c_str(), format,
                 normalizing, (int)stems);
    auto* window = new MainWindow();
    int rc = 1;
    if (window->openProjectFile(project)) {
        MixExportHost& host = window->exporter->host;
        std::string written, said;
        host.showMessage = [&](const std::string& text, int) { said = text; };
        host.askOptions = [&](Options& o) { return o = options, true; };
        host.askFormat = [&](std::string& filter, std::string& how) {
            filter = formats()[format].filter;
            how = normalizeChoices()[normalizing].text;
            return true;
        };
        std::string path = util::absolutePath(project);
        if (stems) {
            std::string folder = output.empty() ? util::joinPath(util::dirName(path), util::stem(path) + " (stems)") : output;
            util::makeDirs(folder);
            settings::set(STEMS_FORMAT_KEY, formats()[format].filter);
            host.askFolder = [&] { return folder; };
            rc = window->exporter->exportStems().empty() ? 1 : 0;
        } else {
            std::string file = output.empty() ? suggestedPath(path, "mix", formats()[format].extension) : output;
            host.askFile = [&](std::string& chosen, std::string& filter) { return chosen = file, filter.clear(), true; };
            rc = window->exporter->renderProject().empty() ? 1 : 0;
        }
        if (rc == 0) printf("%s\n", said.c_str());
        else fprintf(stderr, "Exbit: nothing was rendered from %s\n", project.c_str());
    } else {
        fprintf(stderr, "Exbit: cannot open the project %s\n", project.c_str());
    }
    window->autosaver->close();  // (nothing to recover from this run)
    window->engine.close();
    delete window;
    return rc;
}

}  // namespace render_cli
