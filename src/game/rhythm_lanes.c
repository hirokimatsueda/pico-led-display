/*
 * 2 レーンの音ゲー
 *
 * 落ちてくるノーツが判定ライン (y=6) に重なる瞬間にボタンを押す。
 * ベースとドラムは自動で鳴り、メロディーはノーツを叩けたときだけ鳴る。
 * ミスするとその音が抜けるので、上手く叩けるほど曲が完成する。
 *
 * 2 小節のフレーズを難易度別にランダムでつなぐエンドレス制で、進むほど譜面が細かく、
 * テンポも速くなる。ミスか空打ちの積み重ねでライフが尽きたら終わり。
 *
 * 画面 (8x8):
 *   左右 3 列ずつ = レーン。緑 = ボタン A、赤 = ボタン B、黄 = 同時押し。
 *   中央 2 列     = ライフ。拍の頭で瞬く。
 *   y=6           = 判定ライン (レーン中央の黄色いドットが目印)
 *   y=7           = 判定結果 (緑 = PERFECT、黄 = GOOD、赤 = ミス)
 *
 * 時刻はミリ秒ではなくフレーム数で数える。1 拍をフレームの整数倍にしてあるので
 * 拍がフレーム境界からずれず、update() が呼ばれない一時停止中は曲も自然に止まる。
 */
#include <stdio.h>

#include "game/games.h"

#define FRAME_MS 20       /* メインループの 1 フレーム (50 FPS) */
#define STEPS_PER_BEAT 4
#define PHRASE_STEPS 32   /* 2 小節 */
#define COUNT_IN_BEATS 4

/*
 * 判定の中心を拍から何フレーム後ろに置くか (負なら手前)。
 * 入力にはデバウンスで 20〜40ms の遅れがあるが、人は拍を先読みしてそれ以上に早く
 * 押すため、実測に合わせて手前に置いている。シリアルに出る平均ずれが 0 に近づくように
 * 調整する。
 */
#define JUDGE_OFFSET_FRAMES (-1)
#define PERFECT_FRAMES 2 /* ±40ms */
#define GOOD_FRAMES 5    /* ±100ms */

#define JUDGE_Y 6
#define FEEDBACK_Y 7
#define FEEDBACK_FRAMES 8
#define LIFE_MAX 8
#define COMBO_PER_LIFE 8    /* これだけ連続で成功するとライフが 1 戻る */
#define STRAYS_PER_LIFE 4   /* 空打ちがこれだけ溜まるとライフが 1 減る */
#define SCORE_MAX 9999
#define TIMING_REPORT_HITS 16

#define LANE_WIDTH 3
/* A のレーンを画面のどちら側に置くか。ボタンの並びと逆なら 2 つの値を入れ替える */
#define LANE_A_X 5
#define LANE_B_X 0

enum { LANE_A, LANE_B, LANE_COUNT };

/*
 * --- 音 ---
 *
 * 音程はプロジェクト共通の 4 度堆積 (D - G - C - F) を中心に選ぶ。
 * ドラムは拍を取る手がかりなので、メロディーに埋もれない大きさにする。小さな
 * スピーカーは低音が出にくいため、キックも高めの音程から落とす。ベースも同じ理由で 4 オクターブ目を
 * 使い、倍音の多い矩形波にして、音量はメロディーとドラムより控えめにする。
 */
static const sfx_step_t SFX_BASS_D_STEPS[] = {SFX_TONE(294, 180)}; /* D4 */
static const sfx_step_t SFX_BASS_F_STEPS[] = {SFX_TONE(349, 180)}; /* F4 */
static const sfx_step_t SFX_BASS_G_STEPS[] = {SFX_TONE(392, 180)}; /* G4 */
static const sfx_step_t SFX_BASS_A_STEPS[] = {SFX_TONE(440, 180)}; /* A4 */
static const sfx_step_t SFX_BASS_C_STEPS[] = {SFX_TONE(262, 200)}; /* C4 */

static const sfx_step_t SFX_KICK_STEPS[] = {SFX_SWEEP(587, 147, 120)};
static const sfx_step_t SFX_KICK_CLICK_STEPS[] = {SFX_SWEEP(900, 400, 25)}; /* アタック */
static const sfx_step_t SFX_SNARE_STEPS[] = {SFX_SWEEP(700, 350, 90)};
static const sfx_step_t SFX_HAT_STEPS[] = {SFX_TONE(2500, 18)};
static const sfx_step_t SFX_COUNT_STEPS[] = {SFX_TONE(1175, 40)}; /* D6 */
static const sfx_step_t SFX_STRAY_STEPS[] = {SFX_TONE(294, 18)};  /* D4 */
static const sfx_step_t SFX_CRASH_STEPS[] = {SFX_SWEEP(600, 100, 160)};
static const sfx_step_t SFX_FALL_STEPS[] = {SFX_SWEEP(392, 147, 420)}; /* G4 -> D3 */

static const sfx_t SFX_KICK = SFX_DEF(SFX_KICK_STEPS, AUDIO_WAVE_TRIANGLE, 255);
static const sfx_t SFX_KICK_CLICK = SFX_DEF(SFX_KICK_CLICK_STEPS, AUDIO_WAVE_NOISE, 200);
static const sfx_t SFX_SNARE = SFX_DEF(SFX_SNARE_STEPS, AUDIO_WAVE_NOISE, 255);
static const sfx_t SFX_HAT = SFX_DEF(SFX_HAT_STEPS, AUDIO_WAVE_NOISE, 130);
static const sfx_t SFX_COUNT = SFX_DEF(SFX_COUNT_STEPS, AUDIO_WAVE_TRIANGLE, 170);
static const sfx_t SFX_STRAY = SFX_DEF(SFX_STRAY_STEPS, AUDIO_WAVE_TRIANGLE, 120);
static const sfx_t SFX_CRASH = SFX_DEF(SFX_CRASH_STEPS, AUDIO_WAVE_NOISE, 255);
static const sfx_t SFX_FALL = SFX_DEF(SFX_FALL_STEPS, AUDIO_WAVE_TRIANGLE, 180);

#define BASS_SFX(steps) SFX_DEF(steps, AUDIO_WAVE_SQUARE, 100)
static const sfx_t SFX_BASS_D = BASS_SFX(SFX_BASS_D_STEPS);
static const sfx_t SFX_BASS_F = BASS_SFX(SFX_BASS_F_STEPS);
static const sfx_t SFX_BASS_G = BASS_SFX(SFX_BASS_G_STEPS);
static const sfx_t SFX_BASS_A = BASS_SFX(SFX_BASS_A_STEPS);
static const sfx_t SFX_BASS_C = BASS_SFX(SFX_BASS_C_STEPS);

/*
 * メロディーの音階。4 度堆積を並べ直した 5 音 (C D F G A) だけなので、フレーズごとに
 * 音階上で上下にずらしても、どのベースと重なっても濁りにくい。
 */
#define MELODY_NOTE(freq) {SFX_TONE(freq, 110), SFX_TONE(freq, 260)} /* {短い音, 伸ばす音} */
static const sfx_step_t MELODY_SCALE[][2] = {
    MELODY_NOTE(523),  /* 0: C5 */
    MELODY_NOTE(587),  /* 1: D5 */
    MELODY_NOTE(698),  /* 2: F5 */
    MELODY_NOTE(784),  /* 3: G5 */
    MELODY_NOTE(880),  /* 4: A5 */
    MELODY_NOTE(1047), /* 5: C6 */
    MELODY_NOTE(1175), /* 6: D6 */
    MELODY_NOTE(1397), /* 7: F6 */
    MELODY_NOTE(1568), /* 8: G6 (ずらしたときだけ使う) */
    MELODY_NOTE(1760), /* 9: A6 (同上) */
};
#define MELODY_AMPLITUDE 120
#define MELODY_SHIFTS 3   /* 0..2 音ぶん上にずらす */
#define LONG_NOTE_STEPS 4 /* 次のノーツまでこれ以上空いていれば音を伸ばす */

/*
 * --- 譜面 ---
 *
 * 1 文字 = 16 分音符。'.' は何もなし。
 *   メロディー: '0'..'7' = MELODY_SCALE の番号
 *   ベース    : C=C4 D=D4 F=F4 G=G4 A=A4
 *
 * 守ること (破ると判定の幅が隣のノーツと重なるか、ノーツ探索が終わらなくなる):
 *   - 必ず PHRASE_STEPS 文字にする
 *   - 同じレーンのノーツは 2 ステップ以上空け、最後のステップは空にする
 *   - どちらのレーンにも 1 つ以上ノーツを置く
 *   - どのレベルにもフレーズとベースを 2 つ以上用意する (連続を避けて選ぶため)
 */
#define NO_NOTE '.'

typedef struct {
    int level;
    const char *lanes[LANE_COUNT];
} phrase_t;

static const phrase_t PHRASES[] = {
    /* レベル 0: 4 分音符が中心 */
    {0, {[LANE_A] = "....3.......5..." "....5.......6...",
         [LANE_B] = "1.......3......." "2.......4...3..."}},
    {0, {[LANE_A] = "5.......3......." "6.......5.......",
         [LANE_B] = "....1.......0..." "....3.......1..."}},
    {0, {[LANE_A] = "........5...6..." "........7...6...",
         [LANE_B] = "1...3..........." "3...4..........."}},
    {0, {[LANE_A] = "....6...5......." "....7...6.......",
         [LANE_B] = "1...........3..." "2...........1..."}},

    /* レベル 1: 8 分音符と同時押し */
    {1, {[LANE_A] = "....3.......5.6." "....5.7.....6...",
         [LANE_B] = "1.......1.3....." "3.......4...3..."}},
    {1, {[LANE_A] = "..5...5...6....." "..5...6...7.....",
         [LANE_B] = "1...1...3...1.3." "2...3...4...1..."}},
    {1, {[LANE_A] = "5...5.6.....7..." "6...6.5.....3...",
         [LANE_B] = "1.......3.3.1..." "2.......1.1.0..."}},
    {1, {[LANE_A] = "3.5.....6.5....." "7.6.....5.6.....",
         [LANE_B] = "....1.3.....1.1." "....3.4.....3..."}},
    {1, {[LANE_A] = "7.6.5.......6..." "6.5.4.......5...",
         [LANE_B] = "......3.1......." "......2.0...1..."}},
    {1, {[LANE_A] = "....5...7.6.5..." "....4...6.5.3...",
         [LANE_B] = "1.1.....2......." "0.0.....1......."}},
    {1, {[LANE_A] = "......6.....7..." "5.6.7.......6...",
         [LANE_B] = "1.2.3...3.2....." "......4.3...1..."}},

    /* レベル 2: 裏拍と、左右交互の 16 分音符 */
    {2, {[LANE_A] = ".5..5....6..6..." ".7..7....6.5....",
         [LANE_B] = "1..3..3.3..3..1." "4..4..4.3...1.1."}},
    {2, {[LANE_A] = "..5..6..7..6..5." "..6..7..6..5..6.",
         [LANE_B] = "1..1..3..3..1..." "3..3..4..4..3..."}},
    {2, {[LANE_A] = ".3.5.....5.6...." ".6.7....7.6.5...",
         [LANE_B] = "1.1.3...3.3.1..." "3.3.4...2.1.0..."}},
    {2, {[LANE_A] = "5.....5.6.....6." "7.....6.5.6.7...",
         [LANE_B] = "1..3....3..1...." "4..3....1.3.1..."}},
    {2, {[LANE_A] = "....7.6...5...6." "..7...6.5.4.....",
         [LANE_B] = "1.2.....3...1..." "2...3.....2.1..."}},
    {2, {[LANE_A] = ".6..7...6..5...." ".5..6...7..6..5.",
         [LANE_B] = "1..3..2...1.3..." "0..2..3...2.1..."}},
    {2, {[LANE_A] = "5.6.7...5.6.7..." "7.6.5...6.5.3...",
         [LANE_B] = "1...1.3.0...0.2." "3...3.1.2...1..."}},
};
#define PHRASE_COUNT ((int)(sizeof(PHRASES) / sizeof(PHRASES[0])))

/* ベースはフレーズとは別に選び、同じフレーズでも違う響きになるようにする */
typedef struct {
    int level;
    const char *notes;
} bass_line_t;

static const bass_line_t BASS_LINES[] = {
    {0, "D.....D.G.....D." "C.....C.G.....G."},
    {0, "D.......F......." "G.......A......."},
    {0, "D.......C......." "F.......G......."},
    {1, "D...D...G...G..." "C...C...D...D..."},
    {1, "D.....A.G.....D." "F.....F.C.....A."},
    {1, "F...F...G...G..." "A...A...D...D..."},
    {2, "D.D.D.D.G.G.G.G." "C.C.C.C.D.D.D.D."},
    {2, "D.D.F.F.G.G.A.A." "C.C.A.A.G.G.F.F."},
    {2, "D..D..A.G..G..D." "F..F..C.A..A..D."},
};
#define BASS_LINE_COUNT ((int)(sizeof(BASS_LINES) / sizeof(BASS_LINES[0])))

/* --- 進行 (何フレーズ目から、どのテンポと難易度にするか) --- */
typedef struct {
    int from;        /* 開始フレーズ番号 */
    int beat_frames; /* 1 拍の長さ (フレーム)。4 で割り切れなければ 1 フレーム以内で丸める */
    int level;
} stage_t;

/* 光は 1 ステップで 1 段落ちるので、テンポがそのまま流れる速さになる */
static const stage_t STAGES[] = {
    {0, 32, 0},  /* 約 94 BPM */
    {3, 30, 1},  /* 100 BPM */
    {7, 28, 1},  /* 約 107 BPM */
    {11, 28, 2},
    {15, 27, 2}, /* 約 111 BPM */
    {23, 26, 2}, /* 約 115 BPM。24 (125 BPM) は速すぎて読めないので、ここで打ち止め */
};
#define STAGE_COUNT ((int)(sizeof(STAGES) / sizeof(STAGES[0])))

#define COUNT_IN_STEP_FRAMES (STAGES[0].beat_frames / STEPS_PER_BEAT)

/* --- 状態 --- */

/*
 * 曲に並べたフレーズ。必要になったところまで順に決めていき、直近の分だけ残す。
 * 画面に見える先読みと判定はどちらも前後 1〜2 フレーズに収まるので 8 で十分。
 */
typedef struct {
    const phrase_t *phrase;
    const bass_line_t *bass;
    int shift; /* メロディーを音階上で何音ずらすか */
    int start_frame;
    int beat_frames;
} slot_t;
#define SLOT_COUNT 8
static slot_t slots[SLOT_COUNT];
static int slots_ready; /* 何フレーズ目まで決めたか */

static int frame; /* 曲頭を 0 とする現在位置。カウントイン中は負 */
static int step;  /* 今いるステップ (曲頭からの通し番号)。カウントイン中は負 */
static int step_start; /* 今のステップが始まったフレーム */
static int next_note[LANE_COUNT]; /* まだ判定していない最初のノーツ (通しステップ番号) */
static int feedback_left[LANE_COUNT];
static led_color_t feedback_color[LANE_COUNT];
static int life, combo, strays, score;
static bool is_over;
static bool both_pressed_prev;

/* 判定のずれの集計 (JUDGE_OFFSET_FRAMES の調整用) */
static int timing_sum, timing_count;

static const stage_t *stage_for(int phrase_number) {
    const stage_t *stage = &STAGES[0];
    for (int i = 1; i < STAGE_COUNT && STAGES[i].from <= phrase_number; i++) {
        stage = &STAGES[i];
    }
    return stage;
}

/* 指定レベルから 1 つ選ぶ。直前と同じフレーズは避ける */
static const phrase_t *pick_phrase(int level, const phrase_t *previous) {
    const phrase_t *candidates[PHRASE_COUNT];
    uint32_t count = 0;
    for (int i = 0; i < PHRASE_COUNT; i++) {
        if (PHRASES[i].level == level && &PHRASES[i] != previous) {
            candidates[count++] = &PHRASES[i];
        }
    }
    return (count > 0) ? candidates[rand_below(count)] : &PHRASES[0];
}

static const bass_line_t *pick_bass(int level, const bass_line_t *previous) {
    const bass_line_t *candidates[BASS_LINE_COUNT];
    uint32_t count = 0;
    for (int i = 0; i < BASS_LINE_COUNT; i++) {
        if (BASS_LINES[i].level == level && &BASS_LINES[i] != previous) {
            candidates[count++] = &BASS_LINES[i];
        }
    }
    return (count > 0) ? candidates[rand_below(count)] : &BASS_LINES[0];
}

static const slot_t *slot_at(int phrase_number) {
    while (slots_ready <= phrase_number) {
        const stage_t *stage = stage_for(slots_ready);
        slot_t slot = {.beat_frames = stage->beat_frames};
        const slot_t *last = NULL;
        if (slots_ready > 0) {
            last = &slots[(slots_ready - 1) % SLOT_COUNT];
            slot.start_frame =
                last->start_frame + last->beat_frames * (PHRASE_STEPS / STEPS_PER_BEAT);
            /* 直前とは必ず違う高さにする */
            slot.shift = (last->shift + 1 + (int)rand_below(MELODY_SHIFTS - 1)) % MELODY_SHIFTS;
        }
        slot.phrase = pick_phrase(stage->level, (last != NULL) ? last->phrase : NULL);
        slot.bass = pick_bass(stage->level, (last != NULL) ? last->bass : NULL);
        slots[slots_ready % SLOT_COUNT] = slot;
        slots_ready++;
    }
    return &slots[phrase_number % SLOT_COUNT];
}

static char note_at(int lane, int at) {
    return slot_at(at / PHRASE_STEPS)->phrase->lanes[lane][at % PHRASE_STEPS];
}

/* そのステップがちょうど始まるフレーム */
static int frame_of(int at) {
    const slot_t *slot = slot_at(at / PHRASE_STEPS);
    int beats_x4 = (at % PHRASE_STEPS) * slot->beat_frames;
    return slot->start_frame + (beats_x4 + STEPS_PER_BEAT / 2) / STEPS_PER_BEAT;
}

/* from 以降で最初にノーツがあるステップ */
static int find_note(int lane, int from) {
    while (note_at(lane, from) == NO_NOTE) {
        from++;
    }
    return from;
}

static void play_melody(int lane, int at) {
    int pitch = note_at(lane, at) - '0' + slot_at(at / PHRASE_STEPS)->shift;

    /* 次のノーツ (どちらのレーンでも) まで間があれば伸ばして歌わせる */
    int length = 1;
    for (int i = 1; i < LONG_NOTE_STEPS; i++) {
        if (note_at(LANE_A, at + i) != NO_NOTE || note_at(LANE_B, at + i) != NO_NOTE) {
            length = 0;
            break;
        }
    }

    /* audio_play() は sfx_t の中身を写し取るので、steps さえ static ならよい */
    const sfx_t sfx = {&MELODY_SCALE[pitch][length], 1, AUDIO_WAVE_SQUARE, MELODY_AMPLITUDE};
    audio_play(&sfx);
}

static const sfx_t *bass_sfx(char note) {
    switch (note) {
    case 'D':
        return &SFX_BASS_D;
    case 'F':
        return &SFX_BASS_F;
    case 'G':
        return &SFX_BASS_G;
    case 'A':
        return &SFX_BASS_A;
    case 'C':
        return &SFX_BASS_C;
    default:
        return NULL; /* audio_play() は NULL を無視する */
    }
}

static void show_feedback(int lane, led_color_t color) {
    feedback_color[lane] = color;
    feedback_left[lane] = FEEDBACK_FRAMES;
}

static void record_timing(int diff) {
    timing_sum += diff;
    timing_count++;
    if (timing_count >= TIMING_REPORT_HITS) {
        printf("Rhythm timing: average %+d ms (+ = late)\n", timing_sum * FRAME_MS / timing_count);
        timing_sum = 0;
        timing_count = 0;
    }
}

static void press(int lane) {
    int note = next_note[lane];
    int diff = frame - JUDGE_OFFSET_FRAMES - frame_of(note);
    int distance = (diff < 0) ? -diff : diff;

    if (distance > GOOD_FRAMES) {
        audio_play(&SFX_STRAY);
        if (step < 0) {
            return; /* カウントイン中は拍を取るために叩いてもよい */
        }
        /*
         * 空打ち: 1 回ごとの罰は軽いが、連打では稼げないように溜まるとライフを減らす。
         * 溜まった分は COMBO_PER_LIFE 回の連続成功でしか消えない。
         */
        combo = 0;
        strays++;
        if (strays >= STRAYS_PER_LIFE) {
            strays = 0;
            life--;
            show_feedback(lane, LED_RED);
        }
        return;
    }

    bool perfect = distance <= PERFECT_FRAMES;
    play_melody(lane, note);
    show_feedback(lane, perfect ? LED_GREEN : LED_YELLOW);
    record_timing(diff);
    next_note[lane] = find_note(lane, note + 1);

    score += perfect ? 2 : 1;
    if (score > SCORE_MAX) {
        score = SCORE_MAX;
    }
    seg_int(score);

    combo++;
    if (combo % COMBO_PER_LIFE == 0) {
        strays = 0;
        if (life < LIFE_MAX) {
            life++;
        }
    }
}

static void check_missed(int lane) {
    int diff = frame - JUDGE_OFFSET_FRAMES - frame_of(next_note[lane]);
    if (diff > GOOD_FRAMES) {
        next_note[lane] = find_note(lane, next_note[lane] + 1);
        show_feedback(lane, LED_RED);
        combo = 0;
        life--;
    }
}

/* 自動伴奏。ステップの頭で 1 回だけ呼ぶ */
static void play_backing(void) {
    if (step < 0) {
        if (step % STEPS_PER_BEAT == 0) {
            audio_play(&SFX_COUNT);
        }
        return;
    }

    const slot_t *slot = slot_at(step / PHRASE_STEPS);
    int in_phrase = step % PHRASE_STEPS;
    audio_play(bass_sfx(slot->bass->notes[in_phrase]));

    /* テンポが変わる直前の 1 拍はスネアの連打で予告する */
    bool speeding_up = slot_at(step / PHRASE_STEPS + 1)->beat_frames != slot->beat_frames;
    if (speeding_up && in_phrase >= PHRASE_STEPS - STEPS_PER_BEAT) {
        audio_play(&SFX_SNARE);
        return;
    }

    switch (in_phrase % (STEPS_PER_BEAT * 2)) {
    case 0:
        audio_play(&SFX_KICK);
        audio_play(&SFX_KICK_CLICK);
        break;
    case 4:
        audio_play(&SFX_SNARE);
        break;
    case 2:
    case 6:
        audio_play(&SFX_HAT);
        break;
    default:
        break;
    }
}

/* 現在のフレームが次のステップに届いていたら進める */
static void advance_step(void) {
    int next = (step + 1 >= 0) ? frame_of(step + 1) : step_start + COUNT_IN_STEP_FRAMES;
    if (frame >= next) {
        step++;
        step_start = frame;
        play_backing();
    }
}

static void draw_lane_row(int lane, int y, led_color_t color) {
    int left = (lane == LANE_A) ? LANE_A_X : LANE_B_X;
    for (int i = 0; i < LANE_WIDTH; i++) {
        matrix_set(left + i, y, color);
    }
}

static void draw_lane(int lane) {
    int left = (lane == LANE_A) ? LANE_A_X : LANE_B_X;
    matrix_set(left + LANE_WIDTH / 2, JUDGE_Y, LED_YELLOW);

    for (int note = next_note[lane];; note = find_note(lane, note + 1)) {
        /* 判定ラインに着いた瞬間が、ちょうどの時刻 (= 伴奏の拍) になる */
        int y = JUDGE_Y - (note - step);
        if (y > FEEDBACK_Y) {
            y = FEEDBACK_Y;
        }
        if (y < 0) {
            break;
        }
        bool chord = note_at(LANE_A, note) != NO_NOTE && note_at(LANE_B, note) != NO_NOTE;
        led_color_t color = (lane == LANE_A) ? LED_GREEN : LED_RED;
        draw_lane_row(lane, y, chord ? LED_YELLOW : color);
    }

    if (feedback_left[lane] > 0) {
        feedback_left[lane]--;
        draw_lane_row(lane, FEEDBACK_Y, feedback_color[lane]);
    }
}

static void draw_life(void) {
    if (step % STEPS_PER_BEAT == 0 && frame - step_start < 3) {
        return; /* 拍の頭で一瞬消して瞬かせる */
    }

    led_color_t color = (life > LIFE_MAX / 2) ? LED_GREEN : (life > 2) ? LED_YELLOW : LED_RED;
    for (int i = 0; i < life; i++) {
        matrix_set(3, MATRIX_HEIGHT - 1 - i, color);
        matrix_set(4, MATRIX_HEIGHT - 1 - i, color);
    }
}

static void initialize(void) {
    slots_ready = 0;
    /* 最初の update() でカウントインの 1 拍目に入るよう、1 ステップ手前から始める */
    step = -COUNT_IN_BEATS * STEPS_PER_BEAT - 1;
    step_start = step * COUNT_IN_STEP_FRAMES;
    frame = step_start + COUNT_IN_STEP_FRAMES;
    life = LIFE_MAX;
    combo = 0;
    strays = 0;
    score = 0;
    is_over = false;
    both_pressed_prev = false;
    timing_sum = 0;
    timing_count = 0;
    for (int lane = 0; lane < LANE_COUNT; lane++) {
        next_note[lane] = find_note(lane, 0);
        feedback_left[lane] = 0;
    }
    seg_int(score);
}

static void game_over(void) {
    is_over = true;
    /* 押しっぱなしのまま即リスタートしないよう、一度離されるまで無効にする */
    both_pressed_prev = true;

    printf("Game over. score = %d, phrase = %d\n\n", score, step / PHRASE_STEPS + 1);
    audio_stop_all();
    audio_play(&SFX_CRASH);
    audio_play(&SFX_FALL);
    matrix_border(LED_RED);
    matrix_show();
}

static void update(void) {
    if (is_over) {
        bool both_pressed = btn_a_pressed() && btn_b_pressed();
        if (both_pressed && !both_pressed_prev) {
            initialize();
            return;
        }
        both_pressed_prev = both_pressed;
        return;
    }

    advance_step();

    /* 時間切れのノーツを先に片付け、次のノーツへの入力が空打ち扱いになるのを防ぐ */
    for (int lane = 0; lane < LANE_COUNT; lane++) {
        check_missed(lane);
    }
    if (btn_a_fell()) {
        press(LANE_A);
    }
    if (btn_b_fell()) {
        press(LANE_B);
    }

    matrix_fill(LED_OFF);
    draw_life();
    for (int lane = 0; lane < LANE_COUNT; lane++) {
        draw_lane(lane);
    }

    if (life <= 0) {
        game_over();
        return;
    }
    matrix_show();
    frame++;
}

static void pause_game(void) { audio_stop_all(); }

/* 曲の位置はフレーム数なので補正不要。選択モードの表示だけスコアに戻す */
static void resume_game(void) { seg_int(score); }

static void finalize(void) {
    audio_stop_all();
    matrix_fill(LED_OFF);
    matrix_show();
    seg_text(NULL);
}

const game_t game_rhythm_lanes = {
    .name = "RhythmLanes",
    .initialize = initialize,
    .update = update,
    .finalize = finalize,
    .pause = pause_game,
    .resume = resume_game,
};
