#include "doctest.h"

#include "../modules/parlor/parlor_logic.hpp"

using namespace parlor;

TEST_CASE("parlor: question files") {
  const auto f = parse_questions(
      "# comment\n\nQ: What is 2+2?\nA: four / 4\nH: a small number\n\nQ: No answer here\n\nq: Lower case works\na: yes\nA: sure\nA: stray?\nB: junk\n");
  REQUIRE(f.questions.size() == 2);
  CHECK(f.questions[0].answers == std::vector<std::string>{"four", "4"});
  CHECK(f.questions[0].hint == "a small number");
  CHECK(f.questions[1].answers.size() == 3);
  CHECK(f.problems.size() == 2);  // the question without an answer, and the line "B: junk"
  const auto bad = parse_questions("A: orphan\nQ: \nQ: ok\nA: yes\n");
  CHECK(bad.questions.size() == 1);
  CHECK(bad.problems.size() == 2);
}

TEST_CASE("parlor: answer matching") {
  CHECK(answer_matches("Paris!", {"paris"}));
  CHECK(answer_matches("I think it's Paris", {"paris"}));
  CHECK(answer_matches("the moon", {"Moon"}));
  CHECK_FALSE(answer_matches("parisian", {"paris"}));
  CHECK(answer_matches("8", {"eight", "8"}));
  CHECK_FALSE(answer_matches("I have 8 cats and a dog and a bird", {"8"}));  // short answers need a short reply
  CHECK_FALSE(answer_matches("", {"x"}));
  CHECK(auto_hint("paris").find('_') != std::string::npos);
}

TEST_CASE("parlor: scores") {
  Scores s;
  add_point(s, "Bad Wolf");
  add_point(s, "bad|wolf", 2);
  add_point(s, "Ann");
  CHECK(ranked(s)[0].points == 3);
  CHECK(board(s, 1) == "1. bad|wolf 3");
  const auto back = parse_scores(serialize_scores(s));
  CHECK(ranked(back).size() == 2);
  CHECK(ranked(back)[1].name == "Ann");
}

TEST_CASE("parlor: hangman join window and turns") {
  Hangman h;
  h.open_lobby("otter", 4);
  CHECK(h.phase() == Hangman::Phase::Lobby);
  CHECK(h.join("Ann"));
  CHECK(h.join("Bob"));
  CHECK_FALSE(h.join("ann"));           // already in
  CHECK(h.guess("Ann", "o").kind == Hangman::Kind::Ignored);  // nobody guesses before the game starts
  CHECK(h.begin(1));                     // pick 1 of 2 -> Bob first
  CHECK(h.current() == "Bob");
  CHECK_FALSE(h.join("Cat"));            // too late
  CHECK(h.guess("Cat", "o").kind == Hangman::Kind::Ignored);   // never joined
  CHECK(h.guess("Ann", "o").kind == Hangman::Kind::Ignored);   // not Ann's turn
  CHECK(h.guess("Bob", "o").kind == Hangman::Kind::Hit);
  CHECK(h.current() == "Bob");            // a right guess keeps the turn
  CHECK(h.guess("Bob", "o").kind == Hangman::Kind::Repeat);
  const auto miss = h.guess("Bob", "z");
  CHECK(miss.kind == Hangman::Kind::Miss);
  CHECK(miss.next == "Ann");
  CHECK(h.current() == "Ann");
  CHECK(h.guess("Ann", "hello").kind == Hangman::Kind::Ignored);  // a wrong bare word is ignored
  CHECK(h.guess("Ann", "guess otter").kind == Hangman::Kind::Won);
  CHECK(h.phase() == Hangman::Phase::Idle);
}

TEST_CASE("parlor: hangman losing and word guesses") {
  Hangman h;
  h.open_lobby("fox", 3);
  h.join("Solo");
  REQUIRE(h.begin(7));
  CHECK(h.guess("Solo", "guess cat").kind == Hangman::Kind::Miss);
  CHECK(h.current() == "Solo");           // one player keeps getting the turn
  CHECK(h.guess("Solo", "q").kind == Hangman::Kind::Miss);
  CHECK(h.status().find("(1 left)") != std::string::npos);
  CHECK(h.guess("Solo", "z").kind == Hangman::Kind::Lost);
  Hangman e;
  e.open_lobby("x", 4);
  CHECK_FALSE(e.begin(0));                // nobody joined
  Hangman w;
  w.open_lobby("ab", 5);
  w.join("P");
  w.begin(0);
  CHECK(w.guess("P", "a").kind == Hangman::Kind::Hit);
  CHECK(w.guess("P", "b").kind == Hangman::Kind::Won);
}

TEST_CASE("parlor: decks, tarot and 8-ball data") {
  auto d = fresh_deck(false);
  CHECK(d.size() == 52);
  CHECK(fresh_deck(true).size() == 54);
  Rng r(12345);
  shuffle(d, r);
  CHECK(d.size() == 52);
  CHECK(std::set<std::string>(d.begin(), d.end()).size() == 52);
  CHECK(tarot_deck().size() == 78);
  CHECK(spread(3).size() == 3);
  CHECK(spread(2).empty());
  CHECK(eight_ball_answers().size() == 20);
  for (int i = 0; i < 100; ++i) CHECK(r.pick(6) < 6);
}

TEST_CASE("parlor: hangman bare answer wins") {
  Hangman h;
  h.open_lobby("chocolate", 7);
  h.join("Ann");
  h.begin(0);
  CHECK(h.guess("Ann", "cookies").kind == Hangman::Kind::Ignored);
  CHECK(h.guess("Ann", "Chocolate!").kind == Hangman::Kind::Won);
}
