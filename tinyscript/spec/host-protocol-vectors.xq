declare default element namespace "https://www.tinyactors.dev/ns/tinyscript/host-protocol";

(: Negative vectors derived from each frame's example by mutation (d-protocol-v2-now): a kind the
   frame's direction does not take with this arity, an unknown kind, a non-minimal kind, id 0, one
   item more or fewer, a non-minimal or indefinite array head, a trailing byte, a truncation, and
   the empty frame. Each mutation is invalid however the rest of the frame reads. :)
declare function local:hex($n as xs:integer) as xs:string {
  let $digits := "0123456789abcdef"
  return substring($digits, $n idiv 16 + 1, 1) || substring($digits, $n mod 16 + 1, 1)
};

declare function local:byte($hex as xs:string, $at as xs:integer) as xs:integer {
  let $digits := "0123456789abcdef"
  return (string-length(substring-before($digits, substring($hex, $at * 2 + 1, 1)))) * 16 +
    string-length(substring-before($digits, substring($hex, $at * 2 + 2, 1)))
};

declare function local:set($hex as xs:string, $at as xs:integer, $bytes as xs:string) as xs:string {
  substring($hex, 1, $at * 2) || $bytes || substring($hex, $at * 2 + 3)
};

declare function local:mutations($frame as element(frame)) as map(*)* {
  let $hex := string($frame/@example)
  let $frames := $frame/../frame
  let $arity := xs:integer($frame/@arity)
  let $rest := substring($hex, 3)
  return (
    for $kind in 0 to max($frames/xs:integer(@tag)) + 1
    let $other := $frames[xs:integer(@tag) = $kind]
    where $kind ne xs:integer($frame/@tag) and
      (empty($other) or $other/@direction ne $frame/@direction or xs:integer($other/@arity) ne $arity)
    return map { "hex": local:set($hex, 1, local:hex($kind)),
                 "reason": "kind " || $kind || " is not a " || $frame/@direction || " frame of " || $arity || " items" },
    map { "hex": local:set($hex, 1, "18" || local:hex(xs:integer($frame/@tag))), "reason": "non-minimal kind" },
    if ($frame/field[2]/@cbor = "unsigned" and xs:integer($frame/field[2]/@min) ge 1)
    then map { "hex": local:set($hex, 2, "00"), "reason": "request id 0" } else (),
    map { "hex": local:hex(128 + $arity + 1) || $rest, "reason": "one item more than " || $arity },
    map { "hex": local:hex(128 + $arity - 1) || $rest, "reason": "one item fewer than " || $arity },
    map { "hex": "98" || local:hex($arity) || $rest, "reason": "non-minimal array head" },
    map { "hex": "9f" || $rest || "ff", "reason": "indefinite-length array" },
    map { "hex": $hex || "00", "reason": "trailing byte" },
    map { "hex": substring($hex, 1, string-length($hex) - 2), "reason": "truncated frame" },
    map { "hex": "", "reason": "empty frame" }
  )
};

declare function local:mutated-host($frame as element(frame)) as map(*)* {
  for $m at $i in local:mutations($frame)
  return map {
    "id": "mutated-" || $frame/@id || "-" || $i,
    "category": "mutated",
    "description": "Host rejects a " || $frame/@id || " frame mutated from its example: " || $m("reason") || ".",
    "requestHex": $m("hex"),
    "expect": map { "accept": false() }
  }
};

(: A reply frame's mutations are refused while a request waits for it; the frame itself is then
   accepted. The script turns a value reply into its text and a thrown one into "thrown:" and its. :)
declare function local:mutated-engine($frame as element(frame)) as map(*) {
  let $request := $frame/../frame[@id = "request"]
  return map {
    "id": "mutated-" || $frame/@id,
    "category": "mutated",
    "hostBuffers": true(),
    "description": "The engine refuses every mutation of a " || $frame/@id || " frame while the request it answers stays parked, then accepts the frame itself.",
    "script": 'import { request } from "tinyscript:host";' || "&#10;" ||
      'export function main(): string { try { return String(request("echo", [1])); } catch (e) { return "thrown:" + String(e); } }',
    "steps": array {
      map {
        "kind": "request",
        "expectRequest": map { "hex": string($request/@example), "requestID": 1 },
        "rejectReplies": array { for $m in local:mutations($frame) return map { "hex": $m("hex"), "reason": $m("reason") } },
        "sendReply": map { "hex": string($frame/@example) }
      }
    },
    "expectOutcome": map { "status": "DONE", "result": if ($frame/@tag = 3) then "thrown:boom" else "1" }
  }
};

map {
  "version": xs:integer(/host-protocol/@version),
  "status": if (exists(/host-protocol/@status)) then string(/host-protocol/@status) else "current",
  "encoding": string(/host-protocol/@encoding),
  "engine": array {
    for $v in /host-protocol/vectors/engine/vector
    return map {
      "id": string($v/@id),
      "category": string($v/@category),
      "hostBuffers": if (exists($v/@host-buffers)) then xs:boolean($v/@host-buffers) else true(),
      "description": normalize-space(string($v/description)),
      "script": string($v/script),
      "steps": array {
        for $s in $v/step
        return
          if (exists($s/expect-request)) then map {
            "kind": "request",
            "expectRequest": map {
              "hex": string($s/expect-request/@hex),
              "requestID": xs:integer($s/expect-request/@request-id)
            },
            "rejectReplies": array {
              for $r in $s/reject-reply
              return map {
                "hex": string($r/@hex),
                "reason": string($r/@reason)
              }
            },
            "sendReply": map {
              "hex": string($s/send-reply/@hex)
            }
          }
          else if (exists($s/expect-notification)) then map {
            "kind": "notification",
            "expectNotification": map {
              "hex": string($s/expect-notification/@hex)
            },
            "rejectReplies": array {
              for $r in $s/reject-reply
              return map {
                "hex": string($r/@hex),
                "reason": string($r/@reason)
              }
            }
          }
          else if (exists($s/expect-async-request)) then map {
            "kind": "async-request",
            "expectAsyncRequest": map {
              "hex": string($s/expect-async-request/@hex),
              "requestID": xs:integer($s/expect-async-request/@request-id)
            }
          }
          else if (exists($s/run)) then map:merge((
            map { "kind": "run", "expect": string($s/run/@expect) },
            if (exists($s/run/@hex)) then map { "hex": string($s/run/@hex) } else (),
            if (exists($s/run/@request-id)) then map { "requestID": xs:integer($s/run/@request-id) } else (),
            if (exists($s/run/@result)) then map { "result": string($s/run/@result) } else ()
          ))
          else if (exists($s/reply)) then map {
            "kind": "reply",
            "hex": string($s/reply/@hex),
            "expect": string(($s/reply/@expect, "OK")[1]),
            "reason": string($s/reply/@reason)
          }
          else if (exists($s/start-jobs)) then map { "kind": "start-jobs", "expect": string($s/start-jobs/@expect) }
          else if (exists($s/collect)) then map { "kind": "collect" }
          else if (exists($s/park)) then map { "kind": "park" }
          else if (exists($s/async-requests)) then map {
            "kind": "async-requests",
            "firstID": xs:integer($s/async-requests/@first-id),
            "count": xs:integer($s/async-requests/@count),
            "method": string($s/async-requests/@method)
          }
          else if (exists($s/replies)) then map {
            "kind": "replies",
            "firstID": xs:integer($s/replies/@first-id),
            "count": xs:integer($s/replies/@count),
            "order": string($s/replies/@order)
          }
          else map {
            "kind": "deliver-reply",
            "deliverReply": map {
              "hex": string($s/deliver-reply/@hex)
            },
            "runJobs": exists($s/run-jobs)
          }
      },
      "expectOutcome": map:merge((
        map { "status": string($v/expect-outcome/@status) },
        if (exists($v/expect-outcome/@result)) then map { "result": string($v/expect-outcome/@result) } else (),
        if (exists($v/expect-outcome/@error-name)) then map { "errorName": string($v/expect-outcome/@error-name) } else (),
        if (exists($v/expect-outcome/@error-message)) then map { "errorMessage": string($v/expect-outcome/@error-message) } else ()
      ))
    },
    for $f in /host-protocol/frames/frame[@example][@direction = "host-to-engine"]
    return local:mutated-engine($f)
  },
  "bufferChecks": array {
    for $c in /host-protocol/vectors/buffer-checks/check
    return map {
      "id": string($c/@id),
      "expect": string($c/@expect),
      "description": normalize-space(string($c))
    }
  },
  "host": array {
    for $v in /host-protocol/vectors/host/vector
    return map {
      "id": string($v/@id),
      "category": string($v/@category),
      "description": normalize-space(string($v/description)),
      "requestHex": string($v/request/@hex),
      "expect": map:merge((
        map { "accept": xs:boolean($v/expect/@accept) },
        if (exists($v/expect/@no-reply)) then map { "noReply": xs:boolean($v/expect/@no-reply) } else (),
        if (exists($v/expect/@request-id)) then map { "requestID": xs:integer($v/expect/@request-id) } else (),
        if (exists($v/expect/@reply-hex)) then map { "replyHex": string($v/expect/@reply-hex) } else (),
        if (exists($v/expect/@result-rule)) then map { "resultRule": string($v/expect/@result-rule) } else ()
      ))
    },
    for $f in /host-protocol/frames/frame[@example][@direction = "engine-to-host"]
    return local:mutated-host($f)
  }
}
