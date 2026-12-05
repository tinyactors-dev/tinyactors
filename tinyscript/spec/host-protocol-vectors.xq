declare default element namespace "https://www.tinyactors.dev/ns/tinyscript/host-protocol";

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
    }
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
    }
  }
}
