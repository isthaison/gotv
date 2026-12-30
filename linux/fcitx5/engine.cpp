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
#include <fcitx/text.h>
#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/event.h>
#include <fcitx-utils/key.h>
#include <fcitx-utils/keysym.h>

#include <ctime>
#include <memory>
#include <string>
#include <vector>

extern "C" {
#include "engine.h"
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
} // namespace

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
    GoTVState(Instance *instance, InputContext *inputContext);
    ~GoTVState() override;

    void reloadConfig();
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
    void showSuggestions(const std::vector<std::string> &items);

    Instance *instance_;
    InputContext *inputContext_;
    GtvConfig config_{};
    std::unique_ptr<GtvEngine, decltype(&gtv_engine_free)> composer_{
        nullptr, &gtv_engine_free};
    std::time_t configMtime_ = 0;
    bool configLoaded_ = false;
    std::unique_ptr<EventSourceTime> suggestTimer_;
    std::string pendingQuery_;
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
          factory_([instance](InputContext &ic) {
              return new GoTVState(instance, &ic);
          }) {
        instance_->inputContextManager().registerProperty("gotv", &factory_);
        gtv_init();
    }

    std::vector<InputMethodEntry> listInputMethods() override {
        std::vector<InputMethodEntry> methods;
        methods.emplace_back("gotv", "GoTV", "vi", "gotv");
        methods.back().setIcon("gotv").setLabel("TV");
        return methods;
    }

    void activate(const InputMethodEntry &, InputContextEvent &event) override {
        if (auto *ic = event.inputContext()) {
            state(ic)->reloadConfig();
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
            if (sym == FcitxKey_Down || sym == FcitxKey_Up) {
                current->moveCandidateCursor(sym == FcitxKey_Down ? 1 : -1);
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

private:
    GoTVState *state(InputContext *ic) {
        return ic->propertyFor(&factory_);
    }

    Instance *instance_;
    FactoryFor<GoTVState> factory_;
};

GoTVState::GoTVState(Instance *instance, InputContext *inputContext)
    : instance_(instance), inputContext_(inputContext) {
    reloadConfig();
    composer_.reset(gtv_engine_new(&config_));
}

GoTVState::~GoTVState() {
    cancelSuggestTimer();
    gtv_config_clear(&config_);
}

void GoTVState::reloadConfig() {
    gchar *path = gtv_user_path(g_get_user_config_dir(), "config");
    GStatBuf statBuffer{};
    const std::time_t mtime =
        g_stat(path, &statBuffer) == 0 ? statBuffer.st_mtime : 0;
    g_free(path);
    if (configLoaded_ && mtime == configMtime_) {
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
    candidateCursor_ = 0;
    if (hadCandidates || inputContext_->inputPanel().candidateList()) {
        inputContext_->inputPanel().setCandidateList(nullptr);
        inputContext_->updateUserInterface(UserInterfaceComponent::InputPanel);
    }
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
        if (!pasted) {
            gchar *ns = g_find_program_in_path("notify-send");
            if (ns) {
                gchar *argv[] = { ns, const_cast<gchar *>("-t"), const_cast<gchar *>("2000"),
                                  const_cast<gchar *>("GoTV — GIF"),
                                  const_cast<gchar *>(gtv_i18n("Đã chép ảnh GIF. Nhấn Ctrl+V để dán.",
                                                               "GIF copied. Press Ctrl+V to paste.")),
                                  nullptr };
                g_spawn_async(nullptr, argv, nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, nullptr);
                g_free(ns);
            }
        }
    }
}

void GoTVState::showSuggestions(const std::vector<std::string> &items) {
    candidates_.clear();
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

    const std::string appId = inputContext_->program();
    GPtrArray *sugs = gtv_suggest_combined_for_app(
        &config_, appId.c_str(), sentenceContext_.c_str(), query.c_str(), FALSE);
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
    showSuggestions(items);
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
        showSuggestions(items);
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
