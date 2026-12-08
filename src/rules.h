#ifndef RULES_H
#define RULES_H

#include <stdbool.h>

#define CODE_LENGTH 5
#define MAX_ATTEMPTS 12

/* exact: right digit, right place (x). partial: right digit, wrong place (o). */
typedef struct {
    int exact;
    int partial;
} Score;

typedef struct {
    int count;
    char guess[MAX_ATTEMPTS][CODE_LENGTH + 1];
    char pegs[MAX_ATTEMPTS][CODE_LENGTH + 1];
} Board;

/* Exactly CODE_LENGTH digits. */
bool code_is_valid(const char *text);
/* Exactly CODE_LENGTH of 'x', 'o' and '-'. */
bool pegs_are_valid(const char *text);

/* Both arguments must be valid codes. */
Score score_guess(const char *secret, const char *guess);
/* What a peg string claims, in whatever order it is written. */
Score score_of_pegs(const char *pegs);
/* Writes a score as pegs: every x, then every o, then dashes. */
void score_to_pegs(Score score, char pegs[CODE_LENGTH + 1]);
bool score_equal(Score a, Score b);

/* guess and pegs must be valid and the board not full. */
void board_add(Board *board, const char *guess, const char *pegs);
bool board_solved(const Board *board);
/* The game ends when the code is found or the attempts run out. */
bool board_finished(const Board *board);
/* True if every recorded feedback matches the secret. */
bool board_honest(const Board *board, const char *secret);

#endif
