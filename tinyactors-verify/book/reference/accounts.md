# Test accounts and the staging adapter

[Book](../README.md) / Reference · [Run the walkthrough](../tutorial/15-accounts.md)

The [HTTP client](../examples/superstack/verify.mjs) is executable with Node.js 24 and the TinyActors binding. It runs independently of the proposed `ta-verify` command. The contract below belongs to the example. A different product needs an adapter to its own endpoints.

## Configuration

The quickest way to obtain working credentials is to start [the reference server](../examples/superstack/reference.mjs). It generates four random bearer tokens, stores their hashes with the accounts, and writes `accounts.json` to a private directory. It prints the path without printing the tokens.

For an existing compatible staging service, provision four dedicated test accounts in the `book-test` tenant. Give Alice permission to create and remove isolated publications. Each reader needs permission to change their own subscription and read their own channel captures. Use the tenant’s test mail and push capture destinations. Disable delivery to external users.

Save the following shape in a private file outside your repository. Replace the example origin and token placeholders locally. The client reads literal values.

```jsonl
{"url":"https://staging.example.invalid","tenant":"book-test","accounts":{"Alice":"AUTHOR_TOKEN","Charlie":"READER_ONE_TOKEN","Dana":"READER_TWO_TOKEN","Eli":"READER_THREE_TOKEN"}}
```

```sh
chmod 600 "$HOME/.config/superstack/accounts.json"
node verify.mjs --config "$HOME/.config/superstack/accounts.json"
```

Use the origin alone, without a trailing slash. The client requires HTTPS except for HTTP on `127.0.0.1`, rejects redirects and checks the account identities, roles, tenant and capture setting before creating a publication. Use credentials scoped to that installation. Review the origin before running. Never paste real tokens into a scenario, trace, URL or browser form.

## HTTP contract

All requests use `Authorization: Bearer <account token>` and JSON. The service assigns a fresh publication ID. In the table, `P` means `/publications/{id}`. Each test publication has exactly one post. All times are integer milliseconds on the service clock.

| Caller and request | Input | Response fields |
|---|---|---|
| Each account · `GET /me` | None | `name`, `role` (`author` or `subscriber`), `tenant`, `delivery` set to `capture`, `now` |
| Alice · `POST /publications` | Empty object | `id` of a new private publication |
| Reader · `PUT P/membership` | `active` boolean | Confirmed `active` and effective time `at` |
| Alice · `POST P/schedule` | Unique `title` and original `due` | `post` and `due` |
| Alice · `POST P/postpone` | `post` and requested `due` | `decision` of `confirmed` with `due`, or `refused` |
| Reader · `GET P/observations` | None | `reader`, `through`, `complete` and `entries` |
| Alice · `DELETE P` | None | `removed` set to true |

This HTTP exercise needs an accepted postponement to test a restart or a changed audience. A refusal stops it as inconclusive. Test the separate refusal policy with the [irreversible handoff](https://ta-verify.exe.xyz/postpone?case=refuse). If your service cannot finish the calls in the small demonstration window, extend the original, requested and deadline offsets together in the adapter.

## Evidence contract

Each entry contains an insertion `id`, `post` identifier, recipient `name`, synthetic `title`, `channel` and first visible time `at`. The five channels are `email`, `web`, `rss`, `push` and `preview`. Only a protected headline or other protected content counts as exposure. A generic placeholder for a future post is fine.

A reader's history is cumulative for this publication. A second poll must preserve earlier entries and their identifiers. Two distinct emails must have distinct insertion IDs, even when the same worker token produced both. `through` identifies the last covered instant. `complete` must be false on a gap, including an unobserved channel. The client checks the post, title, reader and coverage before passing observations to the chart.

| Resource | Owner and lifetime |
|---|---|
| Test identities | The staging service retains them across runs. The disposable demonstration removes its private directory on exit. |
| Publication and jobs | Alice creates one per run. The client requests deletion in a `finally` block. On a connection failure check for orphaned test publications before retrying. |
| Monitor | The verifier creates one instance per reader for this post, and retains it through the observation cutoff. |
| Evidence | The local service captures the five outputs transactionally in SQLite. Cleanup removes those records. Save the sanitized run result separately if needed. |

## Adapting the reader

The example's capture records are the actual outputs of a small local service. In a staging product, connect the reader to the test mailbox, web page, feed, push sink and preview renderer. Use a unique test marker to correlate them. Normalize external insertion IDs so they are unique across channels. Record timestamps at the receiving boundary. Preserve first exposure even if the content vanishes on the next refresh.

A test that samples a web page twice can only report what it saw at those instants. For stronger evidence, collect continuously or use an independent history of visibility changes. If a provider timestamp is too uncertain to order against the release, return incomplete evidence. Never promote a sender’s “queued” record into a subscriber observation.

[Monitor source](../examples/superstack/embargo.scxml) · [Production observation](../guides/production.md)
