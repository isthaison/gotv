#include <fcitx/action.h>
#include <fcitx/addonfactory.h>
#include <fcitx/addonmanager.h>
#include <fcitx/candidatelist.h>
#include <fcitx/event.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputcontextproperty.h>
#include <fcitx/inputmethodengine.h>
#include <fcitx/inputmethodentry.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>
#include <fcitx/statusarea.h>
#include <fcitx/text.h>
#include <fcitx/userinterfacemanager.h>
#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/connectableobject.h>
#include <fcitx-utils/event.h>
#include <fcitx-utils/key.h>
#include <fcitx-utils/keysym.h>

#include <algorithm>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

extern "C" {
#include "engine.h"
#include "internal.h"
GPtrArray *get_emoji_suggestions(const char *prefix);
}

#include <glib/gstdio.h>

namespace fcitx {

namespace {
constexpr uint64_t kSuggestDebounceUsec = 350000;
constexpr int kMaxCandidates = 5;
constexpr size_t kMaxContextBytes = 128;

bool isEmojiPrefix(const std::string &text) {
    if (text.empty()) {
        return false;
    }
    const char c = text[0];
    return c == ':' || c == ';' || c == '<' || c == '(';
}

bool isSentenceEnd(uint32_t unicode) {
    return unicode == '.' || unicode == '?' || unicode == '!' ||
           unicode == ';' || unicode == '\n';
}

bool containsWord(const std::vector<std::string> &items, const std::string &word) {
    return std::find(items.begin(), items.end(), word) != items.end();
}

void launchSetupApp() {
    static const char *kCandidates[] = {
        "/usr/libexec/ibus-setup-gotv",
        "/usr/lib/gotv/ibus-setup-gotv",
        "/usr/local/libexec/ibus-setup-gotv",
    };
    gchar *exe = g_find_program_in_path("ibus-setup-gotv");
    if (!exe) {
        for (const char *path : kCandidates) {
            if (g_file_test(path, G_FILE_TEST_IS_EXECUTABLE)) {
                exe = g_strdup(path);
                break;
            }
        }
    }
    if (!exe) {
        return;
    }
    gchar *argv[] = { exe, nullptr };
    g_spawn_async(nullptr, argv, nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, nullptr);
    g_free(exe);
}

std::string formatCandidateDisplay(const std::string &raw) {
    gchar *lbl = nullptr;
    if (gtv_gif_parse_candidate(raw.c_str(), &lbl, nullptr)) {
        std::string disp = std::string(lbl) + " [GIF]";
        g_free(lbl);
        return disp;
    }
    return raw;
}

void copyGifToClipboardLinux(const char *path) {
    if (!path || !*path || !g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
        return;
    }
    gboolean copied = FALSE;
    const gchar *wayland = g_getenv("WAYLAND_DISPLAY");
    if (wayland && *wayland) {
        gchar *wl = g_find_program_in_path("wl-copy");
        if (wl) {
            gchar *q = g_shell_quote(path);
            gchar *sh = g_strdup_printf("%s --type image/gif < %s", wl, q);
            gchar *argv[] = { const_cast<gchar *>("/bin/sh"), const_cast<gchar *>("-c"), sh, nullptr };
            copied = g_spawn_async(nullptr, argv, nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, nullptr);
            g_free(sh);
            g_free(q);
            g_free(wl);
        }
    }
    if (!copied) {
        gchar *xc = g_find_program_in_path("xclip");
        if (xc) {
            gchar *argv[] = { xc, const_cast<gchar *>("-selection"), const_cast<gchar *>("clipboard"),
                              const_cast<gchar *>("-t"), const_cast<gchar *>("image/gif"),
                              const_cast<gchar *>("-i"), const_cast<gchar *>(path), nullptr };
            copied = g_spawn_async(nullptr, argv, nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, nullptr);
            g_free(xc);
        }
    }
    if (copied) {
        gboolean pasted = FALSE;
        if (wayland && *wayland) {
            gchar *wt = g_find_program_in_path("wtype");
            if (wt) {
                gchar *sh = g_strdup_printf("sleep 0.06 && %s -M ctrl -k v -m ctrl", wt);
                gchar *argv[] = { const_cast<gchar *>("/bin/sh"), const_cast<gchar *>("-c"), sh, nullptr };
                pasted = g_spawn_async(nullptr, argv, nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, nullptr);
                g_free(sh);
                g_free(wt);
            }
        }
        if (!pasted) {
            gchar *xd = g_find_program_in_path("xdotool");
            if (xd) {
                gchar *sh = g_strdup_printf("sleep 0.06 && %s key --clearmodifiers ctrl+v", xd);
                gchar *argv[] = { const_cast<gchar *>("/bin/sh"), const_cast<gchar *>("-c"), sh, nullptr };
                pasted = g_spawn_async(nullptr, argv, nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, nullptr);
                g_free(sh);
                g_free(xd);
            }
        }
        (void)pasted;
    }
}
} // namespace

class GoTVEngine;
class GoTVState;

class GoTVCandidateWord final : public CandidateWord {
public:
    GoTVCandidateWord(GoTVState *state, std::string word, std::string display)
        : CandidateWord(Text(std::move(display))), state_(state), word_(std::move(word)) {}

    void select(InputContext *inputContext) const override;

private:
    GoTVState *state_;
    std::string word_;
};

class GoTVState final : public InputContextProperty {
public:
    GoTVState(Instance *instance, GoTVEngine *engine, InputContext *inputContext);
    ~GoTVState() override;

    void reloadConfig(bool force = false);
    void publishPreedit(bool allowSuggestions = true);
    void clear();
    void commit();
    bool hasPreedit() const;
    bool hasCandidates() const { return !candidates_.empty(); }
    void hideSuggestions();
    void moveCandidateCursor(int delta);
    void acceptCurrentCandidate();
    void acceptCandidate(const std::string &word);
    void clearContext() { sentenceContext_.clear(); }
    void appendContext(const char *text);

    GtvEngine *composer() const { return composer_.get(); }

private:
    void cancelSuggestTimer();
    void scheduleSuggestions(const std::string &text);
    void requestSuggestions();
    void showSuggestions(const std::vector<std::string> &items, const std::string &query);

    Instance *instance_;
    GoTVEngine *engine_;
    InputContext *inputContext_;
    GtvConfig config_{};
    std::unique_ptr<GtvEngine, decltype(&gtv_engine_free)> composer_{
        nullptr, &gtv_engine_free};
    std::time_t configMtime_ = 0;
    bool configLoaded_ = false;
    std::unique_ptr<EventSourceTime> suggestTimer_;
    std::string pendingQuery_;
    std::string activeQuery_;
    std::string sentenceContext_;
    std::vector<std::string> candidates_;
    int candidateCursor_ = 0;
};

void GoTVCandidateWord::select(InputContext *) const {
    if (state_) {
        state_->acceptCandidate(word_);
    }
}

class GoTVEngine final : public InputMethodEngine {
public:
    explicit GoTVEngine(Instance *instance)
        : instance_(instance),
          factory_([this, instance](InputContext &ic) {
              return new GoTVState(instance, this, &ic);
          }) {
        gtv_init();
        loadLearned();
        reloadSharedConfig();
        initActions();
        instance_->inputContextManager().registerProperty("gotv", &factory_);
    }

    ~GoTVEngine() override {
        auto &ui = instance_->userInterfaceManager();
        ui.unregisterAction(modeAction_.get());
        ui.unregisterAction(modernAction_.get());
        ui.unregisterAction(suggestAction_.get());
        ui.unregisterAction(setupAction_.get());
        gtv_config_clear(&config_);
        g_clear_pointer(&learnedWords_, g_hash_table_unref);
        g_clear_pointer(&learnedFixes_, g_hash_table_unref);
        g_free(learnedWordsPath_);
        g_free(learnedFixesPath_);
    }

    std::vector<InputMethodEntry> listInputMethods() override {
        std::vector<InputMethodEntry> methods;
        methods.emplace_back("gotv", "GoTV", "vi", "gotv");
        methods.back().setIcon("gotv").setLabel("TV");
        return methods;
    }

    void activate(const InputMethodEntry &, InputContextEvent &event) override {
        if (auto *ic = event.inputContext()) {
            reloadSharedConfig();
            state(ic)->reloadConfig(true);
            syncStatusArea(ic);
        }
    }

    void deactivate(const InputMethodEntry &, InputContextEvent &event) override {
        if (auto *ic = event.inputContext()) {
            state(ic)->clear();
            ic->statusArea().clearGroup(StatusGroup::InputMethod);
        }
    }

    void reset(const InputMethodEntry &, InputContextEvent &event) override {
        if (auto *ic = event.inputContext()) {
            state(ic)->clear();
        }
    }

    void keyEvent(const InputMethodEntry &, KeyEvent &event) override {
        if (event.isRelease()) {
            return;
        }

        InputContext *ic = event.inputContext();
        if (!ic) {
            return;
        }

        GoTVState *current = state(ic);
        current->reloadConfig();
        const auto flags = ic->capabilityFlags();
        if (flags.test(CapabilityFlag::Password) ||
            flags.test(CapabilityFlag::Sensitive) ||
            flags.test(CapabilityFlag::Disable)) {
            current->clear();
            return;
        }

        const Key key = event.key();
        const KeySym sym = key.sym();

        const auto states = key.states();
        if (states.test(KeyState::Ctrl) || states.test(KeyState::Alt) ||
            states.test(KeyState::Super) || states.test(KeyState::Super2) ||
            states.test(KeyState::Hyper) || states.test(KeyState::Hyper2) ||
            states.test(KeyState::Meta)) {
            current->commit();
            return;
        }

        // Esc: if suggestion popup is visible, only close it without deleting
        // preedit or forwarding Esc to the application.
        if (sym == FcitxKey_Escape) {
            if (current->hasCandidates()) {
                current->hideSuggestions();
                event.filterAndAccept();
                return;
            }
            if (current->hasPreedit()) {
                current->clear();
                event.filterAndAccept();
            }
            return;
        }

        if (current->hasCandidates()) {
            if (sym == FcitxKey_Down || sym == FcitxKey_Right) {
                current->moveCandidateCursor(1);
                event.filterAndAccept();
                return;
            }
            if (sym == FcitxKey_Up || sym == FcitxKey_Left) {
                current->moveCandidateCursor(-1);
                event.filterAndAccept();
                return;
            }
        }

        if (sym == FcitxKey_BackSpace) {
            if (current->hasPreedit()) {
                gtv_engine_process(current->composer(), '\b', nullptr);
                current->publishPreedit();
                event.filterAndAccept();
            }
            return;
        }

        if (sym == FcitxKey_Tab || sym == FcitxKey_ISO_Left_Tab) {
            if (current->hasCandidates()) {
                current->acceptCurrentCandidate();
                event.filterAndAccept();
                return;
            }
            gchar *expanded = gtv_engine_process(current->composer(), '\t', nullptr);
            if (expanded) {
                current->appendContext(expanded);
                ic->commitString(expanded);
                g_free(expanded);
                current->publishPreedit(false);
                event.filterAndAccept();
            } else {
                current->commit();
            }
            return;
        }

        if (sym == FcitxKey_Return || sym == FcitxKey_KP_Enter) {
            current->clearContext();
            if (current->hasPreedit()) {
                current->commit();
                event.filterAndAccept();
            } else if (current->hasCandidates()) {
                current->hideSuggestions();
            }
            return;
        }

        const uint32_t unicode = Key::keySymToUnicode(sym);
        if (unicode >= 0x20 && g_unichar_isprint(unicode)) {
            gchar *committed =
                gtv_engine_process(current->composer(), unicode, nullptr);
            if (committed) {
                current->appendContext(committed);
                ic->commitString(committed);
                g_free(committed);
                if (isSentenceEnd(unicode)) {
                    current->clearContext();
                }
                current->publishPreedit(false);
            } else {
                current->publishPreedit(true);
            }
            event.filterAndAccept();
            return;
        }

        current->commit();
    }

    void appendLearnedSuggestions(const std::string &query, std::vector<std::string> &items) {
        if (query.empty()) {
            return;
        }
        if (learnedFixes_) {
            gchar *fix = gtv_fixes_lookup(learnedFixes_, query.c_str());
            if (fix && *fix && !containsWord(items, fix)) {
                items.emplace_back(fix);
            }
            g_free(fix);
        }
        if (learnedWords_ && items.size() < static_cast<size_t>(kMaxCandidates)) {
            GPtrArray *local = g_ptr_array_new_with_free_func(g_free);
            gtv_learned_completions(learnedWords_, query.c_str(), local, kMaxCandidates);
            for (guint i = 0; i < local->len && items.size() < static_cast<size_t>(kMaxCandidates); ++i) {
                const char *w = static_cast<const char *>(g_ptr_array_index(local, i));
                if (w && *w && !containsWord(items, w)) {
                    items.emplace_back(w);
                }
            }
            g_ptr_array_unref(local);
        }
    }

    void learnCandidate(const std::string &query, const std::string &word) {
        if (word.empty() || isEmojiPrefix(query)) {
            return;
        }
        if (learnedFixes_ && !query.empty() && query != word &&
            !strchr(query.c_str(), ' ') && !strchr(word.c_str(), ' ')) {
            if (gtv_fixes_learn(learnedFixes_, query.c_str(), word.c_str())) {
                gtv_fixes_save(learnedFixes_, learnedFixesPath_);
            }
        }
        if (learnedWords_ && g_hash_table_size(learnedWords_) < 10000) {
            bool changed = false;
            gchar **tokens = g_strsplit_set(word.c_str(), " \t\r\n.,!?;:()[]{}", -1);
            for (guint i = 0; tokens && tokens[i]; ++i) {
                if (tokens[i][0] && gtv_words_learn(learnedWords_, tokens[i])) {
                    changed = true;
                }
            }
            g_strfreev(tokens);
            if (changed) {
                gtv_words_save(learnedWords_, learnedWordsPath_);
            }
        }
    }

    void syncStatusArea(InputContext *ic) {
        if (!ic) {
            return;
        }
        updateActionLabels();
        auto &area = ic->statusArea();
        area.clearGroup(StatusGroup::InputMethod);
        area.addAction(StatusGroup::InputMethod, modeAction_.get());
        area.addAction(StatusGroup::InputMethod, modernAction_.get());
        area.addAction(StatusGroup::InputMethod, suggestAction_.get());
        area.addAction(StatusGroup::InputMethod, setupAction_.get());
        ic->updateUserInterface(UserInterfaceComponent::StatusArea);
    }

private:
    GoTVState *state(InputContext *ic) {
        return ic->propertyFor(&factory_);
    }

    void loadLearned() {
        learnedWords_ = gtv_words_table_new();
        learnedWordsPath_ = gtv_learned_path("learned-words.txt");
        gtv_words_load(learnedWords_, learnedWordsPath_);

        learnedFixes_ = gtv_fixes_table_new();
        learnedFixesPath_ = gtv_learned_path("learned-corrections.txt");
        gtv_fixes_load(learnedFixes_, learnedFixesPath_);
    }

    void reloadSharedConfig() {
        gchar *directory = gtv_user_path(g_get_user_config_dir(), nullptr);
        gtv_config_load(&config_, directory);
        g_free(directory);
    }

    void saveAndApplyConfig(InputContext *ic) {
        gchar *directory = gtv_user_path(g_get_user_config_dir(), nullptr);
        gtv_config_save(&config_, directory, nullptr);
        g_free(directory);
        if (ic) {
            state(ic)->reloadConfig(true);
            syncStatusArea(ic);
        }
    }

    void updateActionLabels() {
        const bool isVni = (config_.mode == GTV_VNI);
        modeAction_->setShortText(isVni ? "VNI" : "Telex");
        modeAction_->setLongText(isVni ? "Chế độ: VNI (nhấn để đổi Telex)"
                                       : "Chế độ: Telex (nhấn để đổi VNI)");
        modeAction_->setIcon(isVni ? "gotv-vni" : "gotv-telex");

        modernAction_->setChecked(config_.modern != FALSE);
        suggestAction_->setChecked(config_.suggest_enabled != FALSE);
    }

    void initActions() {
        auto &ui = instance_->userInterfaceManager();

        modeAction_ = std::make_unique<SimpleAction>();
        connections_.emplace_back(
            modeAction_->connect<SimpleAction::Activated>([this](InputContext *ic) {
                reloadSharedConfig();
                config_.mode = (config_.mode == GTV_VNI) ? GTV_TELEX : GTV_VNI;
                saveAndApplyConfig(ic);
            }));
        ui.registerAction("gotv-mode", modeAction_.get());

        modernAction_ = std::make_unique<SimpleAction>();
        modernAction_->setShortText("Dấu hiện đại");
        modernAction_->setLongText("Đặt dấu kiểu hiện đại (hòa, thúy)");
        modernAction_->setCheckable(true);
        connections_.emplace_back(
            modernAction_->connect<SimpleAction::Activated>([this](InputContext *ic) {
                reloadSharedConfig();
                config_.modern = !config_.modern;
                saveAndApplyConfig(ic);
            }));
        ui.registerAction("gotv-modern", modernAction_.get());

        suggestAction_ = std::make_unique<SimpleAction>();
        suggestAction_->setShortText("Gợi ý từ điển");
        suggestAction_->setLongText("Bật/tắt bảng gợi ý từ điển ngoại tuyến");
        suggestAction_->setCheckable(true);
        connections_.emplace_back(
            suggestAction_->connect<SimpleAction::Activated>([this](InputContext *ic) {
                reloadSharedConfig();
                config_.suggest_enabled = !config_.suggest_enabled;
                saveAndApplyConfig(ic);
            }));
        ui.registerAction("gotv-suggest", suggestAction_.get());

        setupAction_ = std::make_unique<SimpleAction>();
        setupAction_->setShortText("Cài đặt GoTV");
        setupAction_->setLongText("Mở cửa sổ cấu hình GoTV");
        setupAction_->setIcon("preferences-system");
        connections_.emplace_back(
            setupAction_->connect<SimpleAction::Activated>([](InputContext *) {
                launchSetupApp();
            }));
        ui.registerAction("gotv-settings", setupAction_.get());

        updateActionLabels();
    }

    Instance *instance_;
    FactoryFor<GoTVState> factory_;
    GtvConfig config_{};
    GHashTable *learnedWords_ = nullptr;
    gchar *learnedWordsPath_ = nullptr;
    GHashTable *learnedFixes_ = nullptr;
    gchar *learnedFixesPath_ = nullptr;
    std::unique_ptr<SimpleAction> modeAction_;
    std::unique_ptr<SimpleAction> modernAction_;
    std::unique_ptr<SimpleAction> suggestAction_;
    std::unique_ptr<SimpleAction> setupAction_;
    std::vector<ScopedConnection> connections_;
};

GoTVState::GoTVState(Instance *instance, GoTVEngine *engine, InputContext *inputContext)
    : instance_(instance), engine_(engine), inputContext_(inputContext) {
    reloadConfig(true);
    composer_.reset(gtv_engine_new(&config_));
}

GoTVState::~GoTVState() {
    cancelSuggestTimer();
    gtv_config_clear(&config_);
}

void GoTVState::reloadConfig(bool force) {
    gchar *path = gtv_user_path(g_get_user_config_dir(), "config");
    GStatBuf statBuffer{};
    const std::time_t mtime =
        g_stat(path, &statBuffer) == 0 ? statBuffer.st_mtime : 0;
    g_free(path);
    if (!force && configLoaded_ && mtime == configMtime_) {
        return;
    }

    configMtime_ = mtime;
    configLoaded_ = true;
    gchar *directory = gtv_user_path(g_get_user_config_dir(), nullptr);
    gtv_config_load(&config_, directory);
    g_free(directory);
    if (composer_) {
        composer_->mode = config_.mode;
        composer_->modern = config_.modern;
        composer_->spellcheck = config_.spellcheck;
    }
}

bool GoTVState::hasPreedit() const {
    gchar *text = gtv_engine_buffer(composer_.get());
    const bool present = text && *text;
    g_free(text);
    return present;
}

void GoTVState::appendContext(const char *text) {
    if (!text || !*text) {
        return;
    }
    if (!sentenceContext_.empty() && config_.suggest_enabled) {
        gtv_ngram_learn(sentenceContext_.c_str(), text);
    }
    sentenceContext_.append(text);
    if (sentenceContext_.size() > kMaxContextBytes) {
        sentenceContext_.erase(0, sentenceContext_.size() - kMaxContextBytes);
        while (!sentenceContext_.empty() &&
               (static_cast<unsigned char>(sentenceContext_[0]) & 0xC0) == 0x80) {
            sentenceContext_.erase(0, 1);
        }
    }
}

void GoTVState::cancelSuggestTimer() {
    suggestTimer_.reset();
    pendingQuery_.clear();
}

void GoTVState::hideSuggestions() {
    cancelSuggestTimer();
    const bool hadCandidates = !candidates_.empty();
    candidates_.clear();
    activeQuery_.clear();
    candidateCursor_ = 0;
    if (hadCandidates || inputContext_->inputPanel().candidateList()) {
        inputContext_->inputPanel().setCandidateList(nullptr);
        inputContext_->updateUserInterface(UserInterfaceComponent::InputPanel);
    }
}

void GoTVState::showSuggestions(const std::vector<std::string> &items, const std::string &query) {
    candidates_.clear();
    activeQuery_ = items.empty() ? "" : query;
    candidateCursor_ = 0;
    if (items.empty()) {
        inputContext_->inputPanel().setCandidateList(nullptr);
        inputContext_->updateUserInterface(UserInterfaceComponent::InputPanel);
        return;
    }

    auto list = std::make_unique<CommonCandidateList>();
    list->setLayoutHint(CandidateLayoutHint::Horizontal);
    list->setPageSize(kMaxCandidates);
    list->setSelectionKey({});
    for (size_t i = 0; i < items.size() && i < static_cast<size_t>(kMaxCandidates); ++i) {
        candidates_.push_back(items[i]);
        list->append(std::make_unique<GoTVCandidateWord>(this, items[i], formatCandidateDisplay(items[i])));
    }
    list->setCursorIndex(0);
    inputContext_->inputPanel().setCandidateList(std::move(list));
    inputContext_->updateUserInterface(UserInterfaceComponent::InputPanel);
}

void GoTVState::moveCandidateCursor(int delta) {
    if (candidates_.empty()) {
        return;
    }
    const int n = static_cast<int>(candidates_.size());
    candidateCursor_ = (candidateCursor_ + delta % n + n) % n;
    if (auto list = std::dynamic_pointer_cast<CommonCandidateList>(
            inputContext_->inputPanel().candidateList())) {
        list->setCursorIndex(candidateCursor_);
        inputContext_->updateUserInterface(UserInterfaceComponent::InputPanel);
    }
}

void GoTVState::acceptCurrentCandidate() {
    if (candidates_.empty() || candidateCursor_ < 0 ||
        candidateCursor_ >= static_cast<int>(candidates_.size())) {
        return;
    }
    acceptCandidate(candidates_[static_cast<size_t>(candidateCursor_)]);
}

void GoTVState::acceptCandidate(const std::string &word) {
    gchar *gifPath = nullptr;
    if (gtv_gif_parse_candidate(word.c_str(), nullptr, &gifPath)) {
        copyGifToClipboardLinux(gifPath);
        g_free(gifPath);
        clear();
        return;
    }
    if (engine_) {
        engine_->learnCandidate(activeQuery_, word);
    }
    if (!sentenceContext_.empty() && !isEmojiPrefix(activeQuery_)) {
        gtv_ngram_learn(sentenceContext_.c_str(), word.c_str());
    }
    appendContext(word.c_str());
    inputContext_->commitString(word);
    clear();
}

void GoTVState::requestSuggestions() {
    const std::string query = pendingQuery_;
    suggestTimer_.reset();
    pendingQuery_.clear();
    if (query.empty() || !config_.suggest_enabled) {
        return;
    }
    gchar *currentBuf = gtv_engine_buffer(composer_.get());
    const bool matches = currentBuf && query == currentBuf;
    g_free(currentBuf);
    if (!matches) {
        return;
    }

    std::vector<std::string> items;
    if (engine_) {
        engine_->appendLearnedSuggestions(query, items);
    }

    const std::string appId = inputContext_->program();
    GPtrArray *sugs = gtv_suggest_combined_for_app(
        &config_, appId.c_str(), sentenceContext_.c_str(), query.c_str(), FALSE);
    if (sugs) {
        for (guint i = 0; i < sugs->len && items.size() < static_cast<size_t>(kMaxCandidates); ++i) {
            const char *word = static_cast<const char *>(g_ptr_array_index(sugs, i));
            if (word && *word && !containsWord(items, word)) {
                items.emplace_back(word);
            }
        }
        g_ptr_array_unref(sugs);
    }
    showSuggestions(items, query);
}

void GoTVState::scheduleSuggestions(const std::string &text) {
    cancelSuggestTimer();
    if (text.empty()) {
        hideSuggestions();
        return;
    }
    if (isEmojiPrefix(text) && g_utf8_strlen(text.c_str(), -1) >= 2) {
        GPtrArray *sugs = nullptr;
        if (text.size() >= 2 && text[0] == ':' && text[1] == ':') {
            sugs = get_gif_suggestions(text.c_str());
        } else {
            sugs = get_emoji_suggestions(text.c_str());
            if (text[0] == ':' && (!sugs || sugs->len < static_cast<guint>(kMaxCandidates))) {
                GPtrArray *gifs = get_gif_suggestions(text.c_str());
                if (gifs) {
                    if (!sugs) sugs = g_ptr_array_new_with_free_func(g_free);
                    for (guint i = 0; i < gifs->len && sugs->len < static_cast<guint>(kMaxCandidates); ++i) {
                        g_ptr_array_add(sugs, g_strdup(static_cast<const char *>(g_ptr_array_index(gifs, i))));
                    }
                    g_ptr_array_unref(gifs);
                }
            }
        }
        std::vector<std::string> items;
        if (sugs) {
            items.reserve(sugs->len);
            for (guint i = 0; i < sugs->len; ++i) {
                const char *word = static_cast<const char *>(g_ptr_array_index(sugs, i));
                if (word && *word) {
                    items.emplace_back(word);
                }
            }
            g_ptr_array_unref(sugs);
        }
        showSuggestions(items, text);
        return;
    }

    hideSuggestions();
    if (!config_.suggest_enabled) {
        return;
    }
    pendingQuery_ = text;
    suggestTimer_ = instance_->eventLoop().addTimeEvent(
        CLOCK_MONOTONIC, now(CLOCK_MONOTONIC) + kSuggestDebounceUsec, 0,
        [this](EventSourceTime *, uint64_t) {
            requestSuggestions();
            return true;
        });
    if (suggestTimer_) {
        suggestTimer_->setOneShot();
    }
}

void GoTVState::publishPreedit(bool allowSuggestions) {
    gchar *text = gtv_engine_buffer(composer_.get());
    std::string str = text ? text : "";
    g_free(text);
    Text preedit(str);
    preedit.setCursor(preedit.textLength());
    inputContext_->inputPanel().setClientPreedit(preedit);
    inputContext_->updatePreedit();
    if (allowSuggestions) {
        scheduleSuggestions(str);
    } else {
        hideSuggestions();
    }
}

void GoTVState::clear() {
    gtv_engine_reset(composer_.get());
    publishPreedit(false);
}

void GoTVState::commit() {
    gchar *text = gtv_engine_buffer(composer_.get());
    if (text && *text) {
        appendContext(text);
        inputContext_->commitString(text);
    }
    g_free(text);
    clear();
}

class GoTVAddonFactory final : public AddonFactory {
public:
    AddonInstance *create(AddonManager *manager) override {
        return new GoTVEngine(manager->instance());
    }
};

} // namespace fcitx

FCITX_ADDON_FACTORY_V2(gotv, fcitx::GoTVAddonFactory);
