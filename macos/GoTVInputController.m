#import "GoTVInputController.h"
#import "SetupWindowController.h"
#include "engine.h"
#include "internal.h"

extern void GoTVCheckForUpdates(BOOL manual);

#ifndef NSOnState
#define NSOnState 1
#define NSOffState 0
#endif

#ifndef NSControlStateValueOn
#define NSControlStateValueOn 1
#define NSControlStateValueOff 0
#endif

#ifndef NSUnderlineStyleNone
#define NSUnderlineStyleNone 0x00
#endif

#ifndef kIMKSingleRowSteppingCandidatePanel
#define kIMKSingleRowSteppingCandidatePanel 1
#endif

#ifndef kIMKLocateCandidatesBelowHint
#define kIMKLocateCandidatesBelowHint 1
#endif

@interface GoTVInputController ()
{
    GtvEngine *engine;
    BOOL composing;
    BOOL suggestEnabled;
    IMKCandidates *candidates;
    NSMutableArray *currentCandidates;
    NSMutableDictionary *gifPathsByLabel;
    BOOL candidateWasBad;
    NSString *candidateTyped;
    GHashTable *learnedWords;
    GHashTable *learnedFixes;
    GString *sentenceContext;
}
- (void)showBuffer:(id)sender;
- (void)commitBuffer:(id)sender;
- (void)clearComposition:(id)sender;
- (void)updateCandidatesForBuffer:(const gchar *)buf client:(id)sender;
- (void)acceptCandidate:(NSString *)cand client:(id)sender;
- (void)ensureLearned;
- (void)recordCommittedText:(const gchar *)text;
@end

@implementation GoTVInputController

- (void)recordCommittedText:(const gchar *)text {
    if (!sentenceContext || !text || !*text) return;
    if (strpbrk(text, ".!?;\r\n")) {
        g_string_assign(sentenceContext, "");
        return;
    }
    if (sentenceContext->len > 0) {
        if (suggestEnabled) gtv_ngram_learn(sentenceContext->str, text);
        g_string_append_c(sentenceContext, ' ');
    }
    g_string_append(sentenceContext, text);
    if (sentenceContext->len > 128) {
        const gchar *sp = strchr(sentenceContext->str + sentenceContext->len / 2, ' ');
        if (sp && *(sp + 1)) {
            g_string_erase(sentenceContext, 0, (gssize)(sp + 1 - sentenceContext->str));
        } else {
            g_string_assign(sentenceContext, "");
        }
    }
}

- (id)initWithServer:(id)server delegate:(id)delegate client:(id)inputClient
{
    self = [super initWithServer:server delegate:delegate client:inputClient];
    if (self) {
        gchar *config_dir = gtv_user_path(g_get_user_config_dir(), NULL);
        GtvConfig config;
        memset(&config, 0, sizeof(config));
        gtv_config_load(&config, config_dir);
        g_free(config_dir);
        engine = gtv_engine_new(&config);
        suggestEnabled = config.suggest_enabled;
        gtv_config_clear(&config);
        composing = NO;
        sentenceContext = g_string_new("");

        currentCandidates = [[NSMutableArray alloc] init];
        gifPathsByLabel = [[NSMutableDictionary alloc] init];
        candidateWasBad = NO;
        candidateTyped = nil;
        learnedWords = NULL;
        learnedFixes = NULL;

        @try {
            candidates = [[IMKCandidates alloc] initWithServer:(IMKServer *)server
                                                     panelType:kIMKSingleRowSteppingCandidatePanel];
            if (candidates && [candidates respondsToSelector:@selector(setDismissesOnFocusChange:)]) {
                [candidates setDismissesOnFocusChange:YES];
            }
        } @catch (NSException *e) {
            candidates = nil;
        }

        [[NSNotificationCenter defaultCenter] addObserver:self
                                                 selector:@selector(configDidChange:)
                                                     name:@"GoTVConfigDidChange"
                                                   object:nil];
    }
    return self;
}

- (void)dealloc
{
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    if (candidates) {
        [candidates release];
        candidates = nil;
    }
    if (currentCandidates) {
        [currentCandidates release];
        currentCandidates = nil;
    }
    if (gifPathsByLabel) {
        [gifPathsByLabel release];
        gifPathsByLabel = nil;
    }
    if (candidateTyped) {
        [candidateTyped release];
        candidateTyped = nil;
    }
    if (sentenceContext) {
        g_string_free(sentenceContext, TRUE);
        sentenceContext = NULL;
    }
    if (learnedWords) {
        g_hash_table_destroy(learnedWords);
        learnedWords = NULL;
    }
    if (learnedFixes) {
        g_hash_table_destroy(learnedFixes);
        learnedFixes = NULL;
    }
    if (engine) {
        gtv_engine_free(engine);
        engine = NULL;
    }
    [super dealloc];
}

- (void)configDidChange:(NSNotification *)note {
    (void)note;
    if (engine) {
        gchar *config_dir = gtv_user_path(g_get_user_config_dir(), NULL);
        GtvConfig config;
        memset(&config, 0, sizeof(config));
        gtv_config_load(&config, config_dir);
        g_free(config_dir);
        engine->mode = config.mode;
        engine->modern = config.modern;
        engine->spellcheck = config.spellcheck;
        suggestEnabled = config.suggest_enabled;
        gtv_config_clear(&config);
    }
}

- (void)activateServer:(id)sender
{
    if (engine) {
        gchar *config_dir = gtv_user_path(g_get_user_config_dir(), NULL);
        GtvConfig config;
        memset(&config, 0, sizeof(config));
        gtv_config_load(&config, config_dir);
        g_free(config_dir);
        engine->mode = config.mode;
        engine->modern = config.modern;
        engine->spellcheck = config.spellcheck;
        suggestEnabled = config.suggest_enabled;
        gtv_config_clear(&config);
        gtv_engine_reset(engine);
    }
    composing = NO;
    if (candidates && [candidates isVisible]) {
        [candidates hide];
    }
    [currentCandidates removeAllObjects];
    [super activateServer:sender];
}

- (void)deactivateServer:(id)sender
{
    if (composing) {
        [self commitBuffer:sender];
    }
    if (candidates && [candidates isVisible]) {
        [candidates hide];
    }
    [currentCandidates removeAllObjects];
    [super deactivateServer:sender];
}

- (NSString *)utf8String:(const gchar *)text
{
    if (!text || !*text) return nil;
    return [[[NSString alloc] initWithBytes:text
                                     length:strlen(text)
                                   encoding:NSUTF8StringEncoding] autorelease];
}

- (void)ensureLearned {
    if (!learnedWords) {
        learnedWords = gtv_words_table_new();
        gchar *p = gtv_learned_path("learned-words.txt");
        gtv_words_load(learnedWords, p);
        g_free(p);
    }
    if (!learnedFixes) {
        learnedFixes = gtv_fixes_table_new();
        gchar *p = gtv_learned_path("learned-corrections.txt");
        gtv_fixes_load(learnedFixes, p);
        g_free(p);
    }
}

- (void)addUniqueCandidate:(GPtrArray *)dst cand:(const gchar *)cand {
    if (!dst || !cand || !*cand) return;
    for (guint i = 0; i < dst->len; i++) {
        if (!strcmp((const gchar *)dst->pdata[i], cand)) return;
    }
    g_ptr_array_add(dst, g_strdup(cand));
}

- (void)updateCandidatesForBuffer:(const gchar *)buf client:(id)sender {
    (void)sender;
    if (!buf || !*buf || !engine) {
        if (candidates && [candidates isVisible]) {
            [candidates hide];
        }
        [currentCandidates removeAllObjects];
        [gifPathsByLabel removeAllObjects];
        candidateWasBad = NO;
        if (candidateTyped) {
            [candidateTyped release];
            candidateTyped = nil;
        }
        return;
    }

    [currentCandidates removeAllObjects];
    [gifPathsByLabel removeAllObjects];
    candidateWasBad = NO;
    if (candidateTyped) {
        [candidateTyped release];
        candidateTyped = nil;
    }
    candidateTyped = [[NSString alloc] initWithUTF8String:buf];

    gunichar first = g_utf8_get_char(buf);
    glong len = g_utf8_strlen(buf, -1);
    if ((first == ':' || first == ';' || first == '<' || first == '(') && len >= 2) {
        GPtrArray *sugs = NULL;
        if (buf[0] == ':' && buf[1] == ':') {
            sugs = get_gif_suggestions(buf);
        } else {
            sugs = get_emoji_suggestions(buf);
            if (first == ':' && (!sugs || sugs->len < 5)) {
                GPtrArray *gifs = get_gif_suggestions(buf);
                if (gifs) {
                    if (!sugs) sugs = g_ptr_array_new_with_free_func(g_free);
                    for (guint i = 0; i < gifs->len && sugs->len < 5; i++) {
                        [self addUniqueCandidate:sugs cand:(const gchar *)gifs->pdata[i]];
                    }
                    g_ptr_array_unref(gifs);
                }
            }
        }
        if (sugs && sugs->len > 0) {
            for (guint i = 0; i < sugs->len && i < 5; i++) {
                const gchar *s = (const gchar *)sugs->pdata[i];
                if (s && *s) {
                    gchar *lbl = NULL, *rpath = NULL;
                    if (gtv_gif_parse_candidate(s, &lbl, &rpath)) {
                        gchar *disp = g_strdup_printf("%s [GIF]", lbl);
                        NSString *ns = [self utf8String:disp];
                        NSString *nsPath = rpath ? [self utf8String:rpath] : nil;
                        if (ns && nsPath && ![currentCandidates containsObject:ns]) {
                            [currentCandidates addObject:ns];
                            [gifPathsByLabel setObject:nsPath forKey:ns];
                        }
                        g_free(disp);
                        g_free(lbl);
                        g_free(rpath);
                    } else {
                        NSString *ns = [self utf8String:s];
                        if (ns && ![currentCandidates containsObject:ns]) {
                            [currentCandidates addObject:ns];
                        }
                    }
                }
            }
        }
        if (sugs) g_ptr_array_unref(sugs);
    } else {
        gchar *config_dir = gtv_user_path(g_get_user_config_dir(), NULL);
        GtvConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        gtv_config_load(&cfg, config_dir);
        g_free(config_dir);

        gboolean enabled = cfg.suggest_enabled;
        if (enabled) {
            [self ensureLearned];
            GPtrArray *out = g_ptr_array_new_with_free_func(g_free);

            NSString *bundleId = nil;
            id targetClient = sender ? sender : [self client];
            if (targetClient && [targetClient respondsToSelector:@selector(bundleIdentifier)]) {
                bundleId = [targetClient bundleIdentifier];
            }
            if (!bundleId || [bundleId length] == 0) {
                bundleId = [[[NSWorkspace sharedWorkspace] frontmostApplication] bundleIdentifier];
            }
            const gchar *appId = (bundleId && [bundleId length] > 0) ? [bundleId UTF8String] : NULL;
            const gchar *ctx = (sentenceContext && sentenceContext->len > 0) ? sentenceContext->str : "";
            GPtrArray *comp_sugs = gtv_suggest_combined_for_app(&cfg, appId, ctx, buf, FALSE);
            if (comp_sugs && comp_sugs->len > 0) {
                for (guint i = 0; i < comp_sugs->len && out->len < 5; i++) {
                    const gchar *cand = (const gchar *)comp_sugs->pdata[i];
                    if (cand && *cand) [self addUniqueCandidate:out cand:cand];
                }
            }
            if (comp_sugs) g_ptr_array_unref(comp_sugs);

            if (out->len == 0) {
                gtv_learned_completions(learnedWords, buf, out, 5);
            }

            candidateWasBad = FALSE;
            for (guint i = 0; i < out->len && i < 5; i++) {
                const gchar *s = (const gchar *)out->pdata[i];
                if (s && *s) {
                    NSString *ns = [self utf8String:s];
                    if (ns && ![currentCandidates containsObject:ns]) {
                        [currentCandidates addObject:ns];
                    }
                }
            }
            g_ptr_array_unref(out);
        }
        gtv_config_clear(&cfg);
    }

    if ([currentCandidates count] > 0 && candidates) {
        @try {
            [candidates updateCandidates];
            [candidates show:kIMKLocateCandidatesBelowHint];
        } @catch (NSException *e) {
            (void)e;
        }
    } else if (candidates && [candidates isVisible]) {
        [candidates hide];
    }
}

- (NSArray *)candidates:(id)sender {
    (void)sender;
    return currentCandidates;
}

- (void)candidateSelected:(NSAttributedString *)candidateString {
    if (!candidateString) return;
    NSString *text = [candidateString string];
    [self acceptCandidate:text client:[self client]];
}

- (void)acceptCandidate:(NSString *)cand client:(id)sender {
    if (!cand || [cand length] == 0) return;
    if (!sender) sender = [self client];

    NSString *gifPath = [gifPathsByLabel objectForKey:cand];
    if (gifPath && [gifPath length] > 0) {
        NSURL *fileURL = [NSURL fileURLWithPath:gifPath];
        NSData *gifData = [NSData dataWithContentsOfFile:gifPath];
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        [pb clearContents];
        if (fileURL) {
            [pb writeObjects:[NSArray arrayWithObject:fileURL]];
        }
        if (gifData && [gifData length] > 0) {
            [pb setData:gifData forType:@"com.compuserve.gif"];
        }
        [self clearComposition:sender];
        gtv_engine_reset(engine);
        composing = NO;
        if (candidates && [candidates isVisible]) {
            [candidates hide];
        }
        [currentCandidates removeAllObjects];
        [gifPathsByLabel removeAllObjects];
        /* Defer Cmd+V by 50ms so the IMK candidate panel closes and the host
         * input regains clean state before receiving paste. */
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(50 * NSEC_PER_MSEC)),
                       dispatch_get_main_queue(), ^{
            CGEventRef down = CGEventCreateKeyboardEvent(NULL, (CGKeyCode)9 /* kVK_ANSI_V */, true);
            CGEventRef up = CGEventCreateKeyboardEvent(NULL, (CGKeyCode)9 /* kVK_ANSI_V */, false);
            if (down && up) {
                CGEventSetFlags(down, kCGEventFlagMaskCommand);
                CGEventSetFlags(up, kCGEventFlagMaskCommand);
                CGEventPost(kCGHIDEventTap, down);
                CGEventPost(kCGHIDEventTap, up);
            }
            if (down) CFRelease(down);
            if (up) CFRelease(up);
        });
        return;
    }

    [sender insertText:cand replacementRange:NSMakeRange(NSNotFound, NSNotFound)];

    const char *candUtf8 = [cand UTF8String];
    if (candUtf8) {
        [self ensureLearned];
        gtv_words_learn(learnedWords, candUtf8);
        gchar *wp = gtv_learned_path("learned-words.txt");
        gtv_words_save(learnedWords, wp);
        g_free(wp);

        if (candidateWasBad && candidateTyped && [candidateTyped length] > 0) {
            gtv_fixes_learn(learnedFixes, [candidateTyped UTF8String], candUtf8);
            gchar *fp = gtv_learned_path("learned-corrections.txt");
            gtv_fixes_save(learnedFixes, fp);
            g_free(fp);
        }
        [self recordCommittedText:candUtf8];
    }

    gtv_engine_reset(engine);
    composing = NO;
    if (candidates && [candidates isVisible]) {
        [candidates hide];
    }
    [currentCandidates removeAllObjects];
}

/* Apple IMK Standard: Renders marked text as NSAttributedString with NSUnderlineStyleNone.
 * This adheres 100% to Apple's Cocoa Text Input specification while cleanly eliminating
 * the intrusive underline across all apps (Terminals, TextEdit, Browsers). */
- (void)showBuffer:(id)sender
{
    gchar *buf = gtv_engine_buffer(engine);
    if (!buf || !*buf) {
        g_free(buf);
        [self clearComposition:sender];
        return;
    }
    NSString *ns = [self utf8String:buf];
    if (!ns) {
        g_free(buf);
        [self clearComposition:sender];
        return;
    }
    composing = YES;

    NSDictionary *attrs = [NSDictionary dictionaryWithObjectsAndKeys:
        [NSNumber numberWithInt:NSUnderlineStyleNone], NSUnderlineStyleAttributeName,
        nil];
    NSAttributedString *attrStr = [[[NSAttributedString alloc] initWithString:ns attributes:attrs] autorelease];
    [sender setMarkedText:attrStr
           selectionRange:NSMakeRange([ns length], 0)
         replacementRange:NSMakeRange(NSNotFound, NSNotFound)];

    [self updateCandidatesForBuffer:buf client:sender];
    g_free(buf);
}

- (void)commitBuffer:(id)sender
{
    gchar *buf = gtv_engine_buffer(engine);
    if (buf && *buf) {
        NSString *ns = [self utf8String:buf];
        if (ns) {
            [sender insertText:ns replacementRange:NSMakeRange(NSNotFound, NSNotFound)];
        }
    }
    g_free(buf);
    gtv_engine_reset(engine);
    composing = NO;
    if (candidates && [candidates isVisible]) {
        [candidates hide];
    }
    [currentCandidates removeAllObjects];
}

- (void)clearComposition:(id)sender
{
    gtv_engine_reset(engine);
    composing = NO;
    if (candidates && [candidates isVisible]) {
        [candidates hide];
    }
    [currentCandidates removeAllObjects];
    [sender setMarkedText:@""
           selectionRange:NSMakeRange(0, 0)
         replacementRange:NSMakeRange(NSNotFound, NSNotFound)];
}

/* Apple IMK Standard: Only reconcile if the client actively reports a valid
 * markedRange location whose length was cleared externally. If mr.location is
 * NSNotFound (e.g. client does not report markedRange or user unchecked marked text
 * in terminal profile), do NOT destroy the composition buffer! */
- (void)reconcileMarkedText:(id)sender
{
    if (!composing) return;
    @try {
        NSRange mr = [sender markedRange];
        if (mr.location != NSNotFound && mr.length == 0) {
            gtv_engine_reset(engine);
            composing = NO;
            if (candidates && [candidates isVisible]) {
                [candidates hide];
            }
            [currentCandidates removeAllObjects];
        }
    } @catch (NSException *e) {
        (void)e;
    }
}

- (BOOL)inputText:(id)string client:(id)sender
{
    if ([string isKindOfClass:[NSAttributedString class]]) {
        string = [string string];
    }
    if (![string isKindOfClass:[NSString class]] || [(NSString *)string length] == 0) {
        return NO;
    }
    NSString *text = (NSString *)string;

    /* Handle single character keystrokes */
    if ([text length] == 1) {
        unichar c = [text characterAtIndex:0];
        if (c < 0x20 || (c >= 0xD800 && c <= 0xDFFF)) {
            return NO;
        }

        // Candidate selection via 1..5 keys if candidate list is visible
        if (candidates && [candidates isVisible] && [currentCandidates count] > 0) {
            if (c >= '1' && c <= '5') {
                NSUInteger idx = (NSUInteger)(c - '1');
                if (idx < [currentCandidates count]) {
                    NSString *chosen = [currentCandidates objectAtIndex:idx];
                    [self acceptCandidate:chosen client:sender];
                    return YES;
                }
            }
        }
    }

    /* Multi-char input (paste, emoji picker): flush any composition and pass through */
    if ([text length] != 1) {
        if (composing) {
            [self commitBuffer:sender];
        }
        return NO;
    }

    [self reconcileMarkedText:sender];

    const char *utf8 = [text UTF8String];
    if (!utf8 || !*utf8) return NO;
    gunichar ch = g_utf8_get_char_validated(utf8, -1);
    if (ch == (gunichar)-1 || ch == (gunichar)-2 || ch < 0x20) {
        return NO;
    }

    /* 100% Apple IMK Standard: Processes input through the engine and uses
     * insertText: on syllable/word boundaries or setMarkedText: during composition. */
    guint backspaces = 0;
    gchar *commit = gtv_engine_process(engine, ch, &backspaces);
    (void)backspaces; /* IMK edits via ranges; no artificial Backspace injection needed. */

    if (commit) {
        NSString *ns = [self utf8String:commit];
        if (ns) {
            [sender insertText:ns replacementRange:NSMakeRange(NSNotFound, NSNotFound)];
        }
        [self recordCommittedText:commit];
        g_free(commit);
        gtv_engine_reset(engine);
        composing = NO;
        if (candidates && [candidates isVisible]) {
            [candidates hide];
        }
        [currentCandidates removeAllObjects];
        return YES;
    }

    [self showBuffer:sender];
    return YES;
}

- (BOOL)didCommandBySelector:(SEL)aSelector client:(id)sender
{
    NSString *sel = NSStringFromSelector(aSelector);

    /* Escape cancels the composition and candidate window */
    if ([sel isEqualToString:@"cancelOperation:"]) {
        if (candidates && [candidates isVisible]) {
            [candidates hide];
            [currentCandidates removeAllObjects];
        }
        if (composing) {
            [self clearComposition:sender];
            return YES;
        }
        return NO;
    }

    /* Backward delete edits the composition */
    if ([sel isEqualToString:@"deleteBackward:"] ||
        [sel isEqualToString:@"deleteWordBackward:"] ||
        [sel isEqualToString:@"deleteToBeginningOfLine:"]) {
        if (!composing) return NO;
        guint backspaces = 0;
        gtv_engine_process(engine, '\b', &backspaces);
        [self showBuffer:sender];
        return YES;
    }

    /* Tab key: expands candidate #1 or macro/emoji */
    if ([sel isEqualToString:@"insertTab:"]) {
        if (candidates && [candidates isVisible] && [currentCandidates count] > 0) {
            NSString *chosen = [currentCandidates objectAtIndex:0];
            [self acceptCandidate:chosen client:sender];
            return YES;
        }
        if (!composing) return NO;
        guint backspaces = 0;
        gchar *macro = gtv_engine_process(engine, '\t', &backspaces);
        if (macro) {
            NSString *ns = [self utf8String:macro];
            g_free(macro);
            if (ns) {
                [sender insertText:ns replacementRange:NSMakeRange(NSNotFound, NSNotFound)];
            }
            gtv_engine_reset(engine);
            composing = NO;
            return YES;
        }
        [self commitBuffer:sender];
        return NO;
    }

    /* Navigation and editing commands: commit composition first, then let through */
    if ([sel hasPrefix:@"insert"] || [sel hasPrefix:@"delete"] ||
        [sel hasPrefix:@"move"] || [sel hasPrefix:@"transpose"] ||
        [sel hasPrefix:@"indent"] || [sel hasPrefix:@"change"]) {
        if (candidates && [candidates isVisible]) {
            [candidates hide];
            [currentCandidates removeAllObjects];
        }
        if (composing) {
            [self commitBuffer:sender];
        }
    }
    return NO;
}

/* -------------------------------------------------------------------------
 * macOS Input Method Status Menu (top right menu bar)
 * ------------------------------------------------------------------------- */
- (NSMenu *)menu
{
    NSMenu *m = [[[NSMenu alloc] initWithTitle:@"GoTV"] autorelease];

    BOOL isTelex = (!engine || engine->mode == GTV_TELEX);
    NSMenuItem *telexItem = [m addItemWithTitle:@"Telex" action:@selector(selectTelexAction:) keyEquivalent:@""];
    [telexItem setTarget:self];
    [telexItem setState:(isTelex ? NSControlStateValueOn : NSControlStateValueOff)];

    NSMenuItem *vniItem = [m addItemWithTitle:@"VNI" action:@selector(selectVniAction:) keyEquivalent:@""];
    [vniItem setTarget:self];
    [vniItem setState:(!isTelex ? NSControlStateValueOn : NSControlStateValueOff)];

    [m addItem:[NSMenuItem separatorItem]];

    NSMenuItem *prefItem = [m addItemWithTitle:@"Cài đặt GoTV..." action:@selector(openSettingsAction:) keyEquivalent:@","];
    [prefItem setTarget:self];

    NSMenuItem *dataItem = [m addItemWithTitle:@"Gõ tắt, Emoji & GIF..." action:@selector(openDataWindowAction:) keyEquivalent:@""];
    [dataItem setTarget:self];

    NSMenuItem *updateItem = [m addItemWithTitle:@"Kiểm tra cập nhật..." action:@selector(checkUpdatesAction:) keyEquivalent:@""];
    [updateItem setTarget:self];

    return m;
}

- (void)saveAndBroadcastConfig:(GtvConfig *)cfg {
    gchar *dir = gtv_user_path(g_get_user_config_dir(), NULL);
    gtv_config_save(cfg, dir, NULL);
    g_free(dir);
    [[NSNotificationCenter defaultCenter] postNotificationName:@"GoTVConfigDidChange" object:nil];
}

- (void)selectTelexAction:(id)sender {
    (void)sender;
    gchar *dir = gtv_user_path(g_get_user_config_dir(), NULL);
    GtvConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    gtv_config_load(&cfg, dir);
    g_free(dir);
    cfg.mode = GTV_TELEX;
    if (engine) engine->mode = GTV_TELEX;
    [self saveAndBroadcastConfig:&cfg];
    gtv_config_clear(&cfg);
}

- (void)selectVniAction:(id)sender {
    (void)sender;
    gchar *dir = gtv_user_path(g_get_user_config_dir(), NULL);
    GtvConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    gtv_config_load(&cfg, dir);
    g_free(dir);
    cfg.mode = GTV_VNI;
    if (engine) engine->mode = GTV_VNI;
    [self saveAndBroadcastConfig:&cfg];
    gtv_config_clear(&cfg);
}

- (void)toggleModernAction:(id)sender {
    (void)sender;
    if (!engine) return;
    gchar *dir = gtv_user_path(g_get_user_config_dir(), NULL);
    GtvConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    gtv_config_load(&cfg, dir);
    g_free(dir);
    cfg.modern = !engine->modern;
    engine->modern = cfg.modern;
    [self saveAndBroadcastConfig:&cfg];
    gtv_config_clear(&cfg);
}

- (void)toggleSpellcheckAction:(id)sender {
    (void)sender;
    if (!engine) return;
    gchar *dir = gtv_user_path(g_get_user_config_dir(), NULL);
    GtvConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    gtv_config_load(&cfg, dir);
    g_free(dir);
    cfg.spellcheck = !engine->spellcheck;
    engine->spellcheck = cfg.spellcheck;
    [self saveAndBroadcastConfig:&cfg];
    gtv_config_clear(&cfg);
}

- (void)toggleSuggestAction:(id)sender {
    (void)sender;
    gchar *dir = gtv_user_path(g_get_user_config_dir(), NULL);
    GtvConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    gtv_config_load(&cfg, dir);
    g_free(dir);
    cfg.suggest_enabled = !suggestEnabled;
    suggestEnabled = cfg.suggest_enabled;
    [self saveAndBroadcastConfig:&cfg];
    gtv_config_clear(&cfg);
}

- (void)openDataWindowAction:(id)sender {
    (void)sender;
    GoTVShowDataWindow();
}

- (void)openSettingsAction:(id)sender {
    (void)sender;
    GoTVShowSettings();
}

- (void)checkUpdatesAction:(id)sender {
    (void)sender;
    GoTVCheckForUpdates(YES);
}

- (void)openHomepageAction:(id)sender {
    (void)sender;
    [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:@"https://isthaison.github.io/gotv/"]];
}

- (void)openIssuesAction:(id)sender {
    (void)sender;
    [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:@"https://github.com/isthaison/gotv/issues"]];
}

@end
