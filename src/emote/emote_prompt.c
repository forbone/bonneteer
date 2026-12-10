/* emote_prompt.c - prompts for LLM translation and for collecting roleplay text (see emote_prompt.h). */
#include "emote/emote_prompt.h"
#include "emote/emote_vocab.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct Out { char *buf; int size, len; } Out;

static void put(Out *o, const char *fmt, ...)
{
    if (o->len >= o->size - 1) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(o->buf + o->len, (size_t)(o->size - o->len), fmt, ap);
    va_end(ap);
    if (n > 0) o->len += n;
    if (o->len > o->size - 1) o->len = o->size - 1;
}

static void put_name(Out *o, const char *s)
{
    for (; *s && o->len < o->size - 1; s++) o->buf[o->len++] = *s == ' ' ? '_' : *s;
    o->buf[o->len] = 0;
}

static void put_list(Out *o, const char *(*name)(int), int from)
{
    bool first = true;
    for (int i = from;; i++) {
        const char *n = name(i);
        if (!n) break;
        put(o, "%s%s", first ? "" : " ", n);
        first = false;
    }
}

/* the built-in actions, then the pieces and behaviours from data files and mods */
static void put_actions(Out *o)
{
    emote_vocab_ensure();
    for (int i = 1; i < EA_TEMPO; i++) put(o, "%s%s", i > 1 ? " " : "", emote_action_name(i));   /* tempo and sex need the conversation */
    for (int i = 0; i < emote_piece_count(); i++) put(o, " %s", emote_piece_get(i)->name);
    for (int i = 0; i < emote_behaviour_count(); i++) put(o, " %s", emote_behaviour_get(i)->name);
}

static const char *pronoun(EmoteGender g) { return g == EMOTE_HE ? "he" : g == EMOTE_SHE ? "she" : "they"; }

static void put_cast(Out *o, const EmoteCast *c)
{
    for (int i = 0; i < c->actorCount; i++) {
        const EmoteActorDef *a = &c->actors[i];
        put(o, "%s", i ? ", " : "");
        put_name(o, a->name);
        put(o, " (%s%s)", a->player ? "the player, " : "", pronoun(a->gender));
    }
}

int emote_prompt_translate_system(const EmoteCast *cast, char *buf, int size)
{
    Out o = { buf, size, 0 };
    if (size > 0) buf[0] = 0;
    put(&o,
        "You convert roleplay actions into commands for a character animation system.\n"
        "Actions are between *asterisks*, speech is in \"quotes\". Write one command per line and nothing else:\n"
        "[group] Actor action [face or arm pose] key=value ... mode\n\n"
        "group: 1, 2, 3... Commands in one group start together; each group waits for the one before.\n"
        "Actor: ");
    put_cast(&o, cast);
    put(&o, ".\naction: ");
    put_actions(&o);
    put(&o, "\nAfter \"express\" write a face: ");
    put_list(&o, emote_expr_name, 1);
    put(&o, "\nAfter \"arms\" write a pose: ");
    put_list(&o, emote_arms_name, 0);
    put(&o, "\n\nKeys (all optional):\n"
            "t= what it's aimed at: a person (William), a part of one (William.shoulder, William.shoulder.l, William.hand.r), "
            "a prop, a surface or a direction (dir:up).\n  parts: ");
    put_list(&o, emote_part_name, 2);
    put(&o, "\n  props: ");
    for (int i = 0; i < cast->propCount; i++) {
        put(&o, "%s", i ? " " : "");
        put_name(&o, cast->props[i].name);
    }
    put(&o, "\n  surfaces: ");
    put_list(&o, emote_surface_name, 1);
    put(&o, "\n  directions: ");
    put_list(&o, emote_dir_name, 1);
    put(&o, "\neff= what touches: hand or foot, with .l .r or .both (eff=hand.r). side= l, r or both: which hand does a gesture.\n"
            "obj= the thing handed over or put down (give, release).\n"
            "rel= where a move ends up relative to t: ");
    put_list(&o, emote_rel_name, 1);
    put(&o, "\naxis= which way something is shaken: ");
    put_list(&o, emote_axis_name, 1);
    put(&o, "\ni= intensity (0.5 slight, 1.5 strong). spd= speed (0.6 slow, 1.5 quick). n= how many times.\n"
            "mode: once (plays and ends), hold (stays until something replaces it), loop (keeps repeating), "
            "stop (ends something already going).\n\n"
            "Rules: use only the words above. Leave out what can't be shown (sounds, thoughts, the weather). "
            "\"you\" in narration is the player. Pick the closest action rather than none: \"grins\" is express grin, "
            "\"slams his fist on the table\" is strike eff=hand t=table.\n\n"
            "Example. Mira wrote: \"Hello William!\" *waves at William, then sits on the crate and crosses her arms*\n"
            "[1] Mira wave t=William once\n"
            "[2] Mira sit t=crate hold\n"
            "[2] Mira arms crossed hold\n\n"
            "Example. The narrator wrote: *William puts a hand on Mira's left shoulder while she smiles at you.*\n"
            "[1] William place eff=hand t=Mira.shoulder.l hold\n"
            "[1] Mira express smile once\n"
            "[1] Mira look t=You hold\n");
    return o.len;
}

int emote_prompt_translate_user(const EmoteCast *cast, const char *text, char *buf, int size)
{
    Out o = { buf, size, 0 };
    if (size > 0) buf[0] = 0;
    if (cast->speaker >= 0 && cast->speaker < cast->actorCount) {
        put_name(&o, cast->actors[cast->speaker].name);
        put(&o, " wrote (their own actions are theirs):\n");
    } else {
        put(&o, "The narrator wrote:\n");
    }
    put(&o, "%s\n", text);
    return o.len;
}

int emote_prompt_write_system(const EmoteCast *cast, int speaker, const char *scene, char *buf, int size)
{
    Out o = { buf, size, 0 };
    if (size > 0) buf[0] = 0;
    const EmoteActorDef *me = speaker >= 0 && speaker < cast->actorCount ? &cast->actors[speaker] : NULL;
    if (me) put(&o, "You are %s in a fantasy dungeon roleplay chat. Write %s's next message.\n", me->name, me->name);
    else put(&o, "You are the narrator of a fantasy dungeon roleplay chat. Write the next message, voicing everyone except the player.\n");
    put(&o, "Present: ");
    put_cast(&o, cast);
    put(&o, ".\n");
    if (scene && scene[0]) put(&o, "%s\n", scene);
    put(&o, "Write it the way roleplay chats do: a line or two of speech in \"quotes\" and what %s does between *asterisks*. "
            "Keep it short (under 60 words). Make the actions physical and specific: gestures, faces, touching people or "
            "things, moving about the room, sitting, leaning, picking things up. Don't write the player's actions.\n",
        me ? pronoun(me->gender) : "they");
    return o.len;
}

int emote_prompt_write_user(const EmoteCast *cast, int speaker, const char *situation, char *buf, int size)
{
    Out o = { buf, size, 0 };
    if (size > 0) buf[0] = 0;
    const char *a = cast->actorCount > 1 ? cast->actors[1].name : "the guard";
    const char *b = cast->actorCount > 2 ? cast->actors[2].name : "the stranger";
    /* the situations name the two non-player characters as %1 and %2 */
    if (situation) {
        for (const char *s = situation; *s; s++) {
            if (s[0] == '%' && s[1] == '1') { put(&o, "%s", a); s++; }
            else if (s[0] == '%' && s[1] == '2') { put(&o, "%s", b); s++; }
            else put(&o, "%c", *s);
        }
        put(&o, "\n");
    }
    (void)speaker;
    return o.len;
}

static const char *const SITUATIONS[] = {
    "The adventurer has just walked in. Greet them.",
    "%1 just lost a bet to %2 and has to pay up.",
    "%2 found a skull on the floor and wants everyone to look at it.",
    "The adventurer asks: \"Can I rest here for a while?\"",
    "%1 is exhausted after a fight and can barely stand.",
    "%2 doesn't trust the adventurer and wants them gone.",
    "Someone knocked the bottle off the table.",
    "The adventurer offers to share their food.",
    "%1 is trying hard to impress %2.",
    "%2 whispers a secret to the adventurer.",
    "There's a scratching noise behind the door.",
    "The adventurer asks: \"What's in the treasure chest?\"",
    "%1 and %2 argue about who keeps watch tonight.",
    "%2 wants %1 to try the drink in the mug.",
    "The adventurer says: \"%1, you're the worst guard I've ever met.\"",
    "Everyone celebrates: the adventurer found the key.",
    "%1 is hurt and %2 tends to him.",
    "The adventurer asks for directions to the stairs down.",
    "%2 is bored and fidgets while %1 talks.",
    "The adventurer asks: \"Will you dance with me?\"",
    "%1 is scared of the dark and won't leave the torchlight.",
    "%2 shows off a trick with the box.",
    "The adventurer says goodbye.",
    "%1 falls asleep mid-sentence.",
};

const char *emote_prompt_situation(int i)
{
    return i >= 0 && i < (int)(sizeof SITUATIONS / sizeof SITUATIONS[0]) ? SITUATIONS[i] : NULL;
}

int emote_prompt_situation_count(void) { return (int)(sizeof SITUATIONS / sizeof SITUATIONS[0]); }

void emote_prompt_clean_commands(char *text)
{
    char *w = text;
    const char *r = text;
    while (*r) {
        const char *e = strchr(r, '\n');
        int n = e ? (int)(e - r) : (int)strlen(r);
        bool fence = n >= 3 && r[0] == '`' && r[1] == '`' && r[2] == '`';
        if (!fence) {
            memmove(w, r, (size_t)n);
            w += n;
            if (e) *w++ = '\n';
        }
        r += n + (e ? 1 : 0);
    }
    *w = 0;
}
