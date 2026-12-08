#include "rules.h"

#include <string.h>

bool code_is_valid(const char *text)
{
    return strlen(text) == CODE_LENGTH && strspn(text, "0123456789") == CODE_LENGTH;
}

bool pegs_are_valid(const char *text)
{
    return strlen(text) == CODE_LENGTH && strspn(text, "xo-") == CODE_LENGTH;
}

/*
 * Digits in the right place are counted first. Of the rest, each digit scores
 * as often as it appears in both codes, so a repeat is never counted twice.
 */
Score score_guess(const char *secret, const char *guess)
{
    Score score = {0, 0};
    int in_secret[10] = {0}, in_guess[10] = {0};
    for (int i = 0; i < CODE_LENGTH; i++) {
        if (secret[i] == guess[i]) {
            score.exact++;
        } else {
            in_secret[secret[i] - '0']++;
            in_guess[guess[i] - '0']++;
        }
    }
    for (int digit = 0; digit < 10; digit++)
        score.partial += in_secret[digit] < in_guess[digit] ? in_secret[digit]
                                                            : in_guess[digit];
    return score;
}

Score score_of_pegs(const char *pegs)
{
    Score score = {0, 0};
    for (; *pegs; pegs++) {
        score.exact += *pegs == 'x';
        score.partial += *pegs == 'o';
    }
    return score;
}

void score_to_pegs(Score score, char pegs[CODE_LENGTH + 1])
{
    for (int i = 0; i < CODE_LENGTH; i++)
        pegs[i] = i < score.exact ? 'x' : i < score.exact + score.partial ? 'o' : '-';
    pegs[CODE_LENGTH] = '\0';
}

bool score_equal(Score a, Score b)
{
    return a.exact == b.exact && a.partial == b.partial;
}

void board_add(Board *board, const char *guess, const char *pegs)
{
    if (board->count >= MAX_ATTEMPTS)
        return;
    memcpy(board->guess[board->count], guess, CODE_LENGTH + 1);
    memcpy(board->pegs[board->count], pegs, CODE_LENGTH + 1);
    board->count++;
}

bool board_solved(const Board *board)
{
    return board->count > 0 &&
           score_of_pegs(board->pegs[board->count - 1]).exact == CODE_LENGTH;
}

bool board_finished(const Board *board)
{
    return board_solved(board) || board->count == MAX_ATTEMPTS;
}

bool board_honest(const Board *board, const char *secret)
{
    for (int i = 0; i < board->count; i++)
        if (!score_equal(score_of_pegs(board->pegs[i]),
                         score_guess(secret, board->guess[i])))
            return false;
    return true;
}
