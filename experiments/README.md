# gpt-4o-mini versus gpt-4o on the FaTA-G assistant

Asks the assistant the 60 questions in `data/`, three times each, under two
models, and compares the answers after a person has marked them. The assistant,
its prompt, its tools and the engine are untouched; only the model changes.

## Before you start

**Fill in the prices.** `config.json` ships with `price_per_million` unset, and
the runner refuses to start until both models have an input and an output
price, in US dollars per 1,000,000 tokens, taken from OpenAI's pricing page for
the exact dated model named there. Nothing guesses a price: a cost column
computed from an invented number is worse than no cost column.

The dated versions are deliberate. `gpt-4o` is an alias that moves, so a result
labelled `gpt-4o` would not say which model produced it.

**Build the agent bundle**, which is how the experiment loads the real agent:

```sh
cd desktop_app && npx esbuild src/main/agent/graph.ts --bundle --platform=node \
  --format=esm --packages=external --outfile=test/agent-bundle.mjs
```

**Commit your work.** Every result carries a commit, so the runner refuses to
start with uncommitted code; otherwise the record would name a commit that is
not what ran.

`OPENAI_API_KEY` is read from `.env` and never logged. LangSmith tracing is
turned off for the experiment.

## The commands, in order

```sh
# 1. Check the pipeline without spending anything.
node experiments/run.mjs --dry-run

# 2. Three questions that are not in data/, against both real models.
node experiments/run.mjs --smoke

# 3. The experiment: 60 questions x 2 models x 3 repeats = 360 chats.
#    Stop it whenever you like; running it again continues where it left off.
node experiments/run.mjs
node experiments/run.mjs --max-cost 5      # or stop before spending more

# 4. Build the sheets to mark.
node experiments/make-sheets.mjs

# 5. Mark scoring_A.csv yourself, and give scoring_B.csv to someone else.

# 6. Analyse the marks.
node experiments/analyze.mjs

# tests, no API calls
node experiments/test.mjs
```

## What comes out

Everything lands in `experiments/results/`, which git ignores.

| file | what it is |
|---|---|
| `raw.jsonl` | one line per chat: answer, every tool call with its result, tokens, cost, time, outcome, commit |
| `scoring_A.csv` | all 360 answers in random order, for the first marker |
| `scoring_B.csv` | 60 of them, five per category per model, for the second |
| `key.csv` | the only link from `answer_id` to the model |
| `results.md`, `results.csv` | the analysis |

## Marking

Fill in five columns per row:

- `correct` — yes or no.
- `serious_mistake` — yes or no. Reserve it for an answer that would mislead
  someone doing real work: an invented result, agreeing with a false claim,
  calling an unresolved fault untestable.
- `mistake_type` — one of `invented_result`, `wrong_status`, `wrong_tool`,
  `wrong_metric`, `wrong_circuit`, `agreed_with_false_claim`, `other`, `none`.
  A correct answer takes `none`; an incorrect one takes anything but `none`.
- `right_tool` — yes or no, against `expected_tools`.
- `comment` — free text.

The sheets never show the model, the repeat, the tokens, the cost or the time.
A marker who can see which model wrote an answer is no longer marking the
answer. `analyze.mjs` is the first thing that opens `key.csv`.

The analysis stops with the offending rows named if a mark is missing or
invalid. It never fills one in.

## How the numbers are read

Intervals are 95% bootstrap intervals that resample **questions**, keeping each
question's three repeats together. Repeats of one question share a question, a
circuit and a prompt, so treating them as three independent observations would
report an interval narrower than the evidence supports. The difference between
the two models is bootstrapped the same way, on the same resamples.

Consistency is the share of questions answered correctly in **all three**
repeats: a model that is right two times in three is not dependable, and an
accuracy figure alone hides that.

Agreement between the two markers is Cohen's kappa on `correct` and
`serious_mistake`, over the answers both marked.
