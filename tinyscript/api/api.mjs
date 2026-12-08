// Generated from spec/api.xml by spec/api-generate.xq (target js); do not edit.
export const api = {
  "format": "tinyscript-api/1",
  "generated": "from spec/api.xml by spec/api-generate.xq; do not edit",
  "constants": {
    "ta_tinyscript_promise_state": {
      "TA_TINYSCRIPT_PROMISE_PENDING": 0,
      "TA_TINYSCRIPT_PROMISE_FULFILLED": 1,
      "TA_TINYSCRIPT_PROMISE_REJECTED": 2
    },
    "ta_tinyscript_resume_kind": {
      "TA_TINYSCRIPT_NEXT": 0,
      "TA_TINYSCRIPT_RETURN": 1,
      "TA_TINYSCRIPT_THROW": 2
    },
    "ta_tinyscript_status": {
      "TA_TINYSCRIPT_OK": 0,
      "TA_TINYSCRIPT_INVALID": 1,
      "TA_TINYSCRIPT_UNSUPPORTED": 2,
      "TA_TINYSCRIPT_LIMIT": 3,
      "TA_TINYSCRIPT_TRAP": 4,
      "TA_TINYSCRIPT_YIELD": 5,
      "TA_TINYSCRIPT_EFFECT": 6,
      "TA_TINYSCRIPT_DONE": 7,
      "TA_TINYSCRIPT_SUSPENDED": 8,
      "TA_TINYSCRIPT_THROWN": 9,
      "TA_TINYSCRIPT_NOTIFY": 10,
      "TA_TINYSCRIPT_WAITING": 11
    },
    "ta_tinyscript_syntax_goal": {
      "TA_TINYSCRIPT_PROGRAM_SYNTAX": 0,
      "TA_TINYSCRIPT_EXPRESSION_SYNTAX": 1
    },
    "ta_tinyscript_target": {
      "TA_TINYSCRIPT_TARGET_DEFAULT": 0,
      "TA_TINYSCRIPT_TARGET_BYTECODE": 1,
      "TA_TINYSCRIPT_TARGET_WASM": 2
    },
    "ta_tinyscript_value_kind": {
      "TA_TINYSCRIPT_UNDEFINED_VALUE": 0,
      "TA_TINYSCRIPT_NUMBER_VALUE": 1,
      "TA_TINYSCRIPT_BOOLEAN_VALUE": 2,
      "TA_TINYSCRIPT_NULL_VALUE": 3,
      "TA_TINYSCRIPT_STRING_VALUE": 4,
      "TA_TINYSCRIPT_BIGINT_POSITIVE_VALUE": 5,
      "TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE": 6,
      "TA_TINYSCRIPT_I64_VALUE": 7
    }
  },
  "objects": [
    {
      "name": "compiler",
      "type": "ta_tinyscript_compiler",
      "threading": "single-caller",
      "opens": [
        "ta_tinyscript_compiler_init"
      ],
      "closes": [],
      "outlivedBy": []
    },
    {
      "name": "compilation",
      "type": "ta_tinyscript_compilation",
      "threading": "single-caller",
      "opens": [
        "ta_tinyscript_compile_begin"
      ],
      "closes": [
        "ta_tinyscript_compile_close"
      ],
      "outlivedBy": []
    },
    {
      "name": "module",
      "type": "ta_tinyscript_module",
      "threading": "shared",
      "opens": [
        "ta_tinyscript_prepare"
      ],
      "closes": [],
      "outlivedBy": [
        "realm"
      ]
    },
    {
      "name": "executor",
      "type": "ta_tinyscript_executor",
      "threading": "serialized",
      "opens": [
        "ta_tinyscript_open_executor"
      ],
      "closes": [
        "ta_tinyscript_close_executor"
      ],
      "outlivedBy": [
        "realm"
      ]
    },
    {
      "name": "realm",
      "type": "ta_tinyscript_invocation",
      "threading": "serialized",
      "opens": [
        "ta_tinyscript_open_realm",
        "ta_tinyscript_invoke",
        "ta_tinyscript_invoke_values",
        "ta_tinyscript_start_program"
      ],
      "closes": [
        "ta_tinyscript_close_realm"
      ],
      "outlivedBy": []
    }
  ],
  "operations": [
    {
      "name": "ta_tinyscript_bind_global",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "realm",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "name_slot",
          "type": "uint32_t",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "value_slot",
          "type": "uint32_t",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm"
    },
    {
      "name": "ta_tinyscript_call",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "realm",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "request",
          "type": "const ta_tinyscript_call_request *",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm",
      "call": "ta_tinyscript_call"
    },
    {
      "name": "ta_tinyscript_cancel",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "invocation",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm",
      "call": "ta_tinyscript_cancel"
    },
    {
      "name": "ta_tinyscript_check_syntax",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "compiler",
          "type": "ta_tinyscript_compiler *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "request",
          "type": "const ta_tinyscript_syntax_request *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "diagnostic",
          "type": "ta_tinyscript_diagnostic *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "compiler"
    },
    {
      "name": "ta_tinyscript_close_executor",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "executor",
          "type": "ta_tinyscript_executor *",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "executor"
    },
    {
      "name": "ta_tinyscript_close_realm",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "realm",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm"
    },
    {
      "name": "ta_tinyscript_collect",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "invocation",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "scratch",
          "type": "ta_tinyscript_buffer",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "result",
          "type": "ta_tinyscript_collection *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm",
      "call": "ta_tinyscript_collect"
    },
    {
      "name": "ta_tinyscript_compile",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "request",
          "type": "const ta_tinyscript_compile_request *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "result",
          "type": "ta_tinyscript_compile_result *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ]
    },
    {
      "name": "ta_tinyscript_compile_begin",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "compiler",
          "type": "ta_tinyscript_compiler *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "start",
          "type": "const ta_tinyscript_compile_start *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "compilation",
          "type": "ta_tinyscript_compilation **",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "compiler"
    },
    {
      "name": "ta_tinyscript_compile_close",
      "tier": "c-low-level",
      "returns": "void",
      "params": [
        {
          "name": "compilation",
          "type": "ta_tinyscript_compilation *",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "compilation"
    },
    {
      "name": "ta_tinyscript_compile_reply",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "compilation",
          "type": "ta_tinyscript_compilation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "frame",
          "type": "ta_tinyscript_bytes",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "compilation",
      "call": "ta_tinyscript_compile_reply"
    },
    {
      "name": "ta_tinyscript_compile_run",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "compilation",
          "type": "ta_tinyscript_compilation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "result",
          "type": "ta_tinyscript_compile_result *",
          "direction": "out",
          "lifetime": "for-call"
        },
        {
          "name": "outcome",
          "type": "ta_tinyscript_outcome *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "compilation",
      "call": "ta_tinyscript_compile_run"
    },
    {
      "name": "ta_tinyscript_compile_with",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "compiler",
          "type": "ta_tinyscript_compiler *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "request",
          "type": "const ta_tinyscript_compile_request *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "result",
          "type": "ta_tinyscript_compile_result *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "compiler"
    },
    {
      "name": "ta_tinyscript_compiler_init",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "workspace",
          "type": "ta_tinyscript_buffer",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "compiler",
          "type": "ta_tinyscript_compiler **",
          "direction": "out",
          "lifetime": "for-call"
        }
      ]
    },
    {
      "name": "ta_tinyscript_decode_utf8",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "text",
          "type": "ta_tinyscript_bytes",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "output",
          "type": "ta_tinyscript_buffer *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ]
    },
    {
      "name": "ta_tinyscript_disassemble",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "module",
          "type": "const ta_tinyscript_module *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "output",
          "type": "ta_tinyscript_buffer *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "module"
    },
    {
      "name": "ta_tinyscript_encode_utf8",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "units",
          "type": "ta_tinyscript_bytes",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "output",
          "type": "ta_tinyscript_buffer *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ]
    },
    {
      "name": "ta_tinyscript_end_job",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "invocation",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm"
    },
    {
      "name": "ta_tinyscript_invoke",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "module",
          "type": "const ta_tinyscript_module *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "request",
          "type": "const ta_tinyscript_invoke_request *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "invocation",
          "type": "ta_tinyscript_invocation **",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "module"
    },
    {
      "name": "ta_tinyscript_invoke_values",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "module",
          "type": "const ta_tinyscript_module *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "request",
          "type": "const ta_tinyscript_invoke_request *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "invocation",
          "type": "ta_tinyscript_invocation **",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "module"
    },
    {
      "name": "ta_tinyscript_merge",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "request",
          "type": "const ta_tinyscript_merge_request *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "merged",
          "type": "ta_tinyscript_buffer *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ]
    },
    {
      "name": "ta_tinyscript_open_executor",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "request",
          "type": "const ta_tinyscript_executor_request *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "executor",
          "type": "ta_tinyscript_executor **",
          "direction": "out",
          "lifetime": "for-call"
        }
      ]
    },
    {
      "name": "ta_tinyscript_open_realm",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "request",
          "type": "const ta_tinyscript_realm_request *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "realm",
          "type": "ta_tinyscript_invocation **",
          "direction": "out",
          "lifetime": "for-call"
        }
      ]
    },
    {
      "name": "ta_tinyscript_prepare",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "request",
          "type": "const ta_tinyscript_prepare_request *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "result",
          "type": "ta_tinyscript_prepare_result *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ]
    },
    {
      "name": "ta_tinyscript_read_cbor_slot",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "realm",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "request",
          "type": "const ta_tinyscript_cbor_read *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "output",
          "type": "ta_tinyscript_buffer *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm"
    },
    {
      "name": "ta_tinyscript_read_exception",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "invocation",
          "type": "const ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "storage",
          "type": "ta_tinyscript_buffer *",
          "direction": "out",
          "lifetime": "for-call"
        },
        {
          "name": "exception",
          "type": "ta_tinyscript_exception *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm"
    },
    {
      "name": "ta_tinyscript_read_globals",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "realm",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "request",
          "type": "const ta_tinyscript_globals_read *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "output",
          "type": "ta_tinyscript_buffer *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm"
    },
    {
      "name": "ta_tinyscript_read_result",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "invocation",
          "type": "const ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "storage",
          "type": "ta_tinyscript_buffer *",
          "direction": "out",
          "lifetime": "for-call"
        },
        {
          "name": "value",
          "type": "ta_tinyscript_value *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm"
    },
    {
      "name": "ta_tinyscript_read_result_cbor",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "invocation",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "scratch",
          "type": "ta_tinyscript_buffer",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "output",
          "type": "ta_tinyscript_buffer *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm"
    },
    {
      "name": "ta_tinyscript_read_settled",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "invocation",
          "type": "const ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "storage",
          "type": "ta_tinyscript_buffer *",
          "direction": "out",
          "lifetime": "for-call"
        },
        {
          "name": "settled",
          "type": "ta_tinyscript_settled *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm"
    },
    {
      "name": "ta_tinyscript_reply",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "invocation",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "message",
          "type": "ta_tinyscript_bytes",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm",
      "call": "ta_tinyscript_reply"
    },
    {
      "name": "ta_tinyscript_resume",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "invocation",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "request",
          "type": "const ta_tinyscript_resume_request *",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm",
      "call": "ta_tinyscript_resume"
    },
    {
      "name": "ta_tinyscript_run",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "invocation",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "fuel",
          "type": "uint64_t",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "outcome",
          "type": "ta_tinyscript_outcome *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm",
      "call": "ta_tinyscript_run"
    },
    {
      "name": "ta_tinyscript_run_jobs",
      "tier": "core",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "realm",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm",
      "call": "ta_tinyscript_run_jobs"
    },
    {
      "name": "ta_tinyscript_runtime_image",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "request",
          "type": "const ta_tinyscript_runtime_image_request *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "image",
          "type": "ta_tinyscript_buffer *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ]
    },
    {
      "name": "ta_tinyscript_save_result",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "realm",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "slot",
          "type": "uint32_t",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm"
    },
    {
      "name": "ta_tinyscript_set_host_buffers",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "realm",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "packet",
          "type": "ta_tinyscript_buffer",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "scratch",
          "type": "ta_tinyscript_buffer",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm"
    },
    {
      "name": "ta_tinyscript_start_program",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "module",
          "type": "const ta_tinyscript_module *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "request",
          "type": "const ta_tinyscript_invoke_request *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "invocation",
          "type": "ta_tinyscript_invocation **",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "receiver": "module"
    },
    {
      "name": "ta_tinyscript_write_cbor_slot",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "realm",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "request",
          "type": "const ta_tinyscript_cbor_write *",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm"
    },
    {
      "name": "ta_tinyscript_write_globals",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "realm",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "request",
          "type": "const ta_tinyscript_globals_write *",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm"
    },
    {
      "name": "ta_tinyscript_write_slot",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_status",
      "params": [
        {
          "name": "realm",
          "type": "ta_tinyscript_invocation *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "slot",
          "type": "uint32_t",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "value",
          "type": "const ta_tinyscript_value *",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "receiver": "realm"
    },
    {
      "name": "ta_tinyscript_datamodel_binding",
      "tier": "c-low-level",
      "returns": "ta_datamodel_binding",
      "params": [
        {
          "name": "datamodel",
          "type": "ta_tinyscript_datamodel *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "header": "datamodel/datamodel.h"
    },
    {
      "name": "ta_tinyscript_datamodel_error",
      "tier": "c-low-level",
      "returns": "ta_string_view",
      "params": [
        {
          "name": "datamodel",
          "type": "const ta_tinyscript_datamodel *",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "header": "datamodel/datamodel.h"
    },
    {
      "name": "ta_tinyscript_datamodel_free",
      "tier": "c-low-level",
      "returns": "void",
      "params": [
        {
          "name": "datamodel",
          "type": "ta_tinyscript_datamodel *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "header": "datamodel/datamodel.h"
    },
    {
      "name": "ta_tinyscript_datamodel_new",
      "tier": "c-low-level",
      "returns": "ta_status",
      "params": [
        {
          "name": "config",
          "type": "const ta_tinyscript_datamodel_config *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "out",
          "type": "ta_tinyscript_datamodel **",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "header": "datamodel/datamodel.h"
    },
    {
      "name": "ta_tinyscript_datamodel_observe",
      "tier": "c-low-level",
      "returns": "ta_tinyscript_datamodel_observation *",
      "params": [
        {
          "name": "datamodel",
          "type": "ta_tinyscript_datamodel *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "header": "datamodel/datamodel.h"
    },
    {
      "name": "ta_tinyscript_datamodel_payload_bytes",
      "tier": "c-low-level",
      "returns": "ta_bytes",
      "params": [
        {
          "name": "datamodel",
          "type": "const ta_tinyscript_datamodel *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "payload",
          "type": "ta_payload",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "header": "datamodel/datamodel.h"
    },
    {
      "name": "ta_tinyscript_datamodel_realm",
      "tier": "c-low-level",
      "returns": "struct ta_tinyscript_invocation *",
      "params": [
        {
          "name": "datamodel",
          "type": "const ta_tinyscript_datamodel *",
          "direction": "in",
          "lifetime": "for-call"
        },
        {
          "name": "instance",
          "type": "uint64_t",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "header": "datamodel/datamodel.h"
    },
    {
      "name": "ta_tinyscript_datamodel_restore",
      "tier": "c-low-level",
      "returns": "ta_status",
      "params": [
        {
          "name": "datamodel",
          "type": "ta_tinyscript_datamodel *",
          "direction": "out",
          "lifetime": "for-call"
        },
        {
          "name": "state",
          "type": "ta_bytes",
          "direction": "in",
          "lifetime": "for-call"
        }
      ],
      "header": "datamodel/datamodel.h"
    },
    {
      "name": "ta_tinyscript_datamodel_snapshot",
      "tier": "c-low-level",
      "returns": "ta_status",
      "params": [
        {
          "name": "datamodel",
          "type": "ta_tinyscript_datamodel *",
          "direction": "out",
          "lifetime": "for-call"
        },
        {
          "name": "out",
          "type": "ta_buffer *",
          "direction": "out",
          "lifetime": "for-call"
        }
      ],
      "header": "datamodel/datamodel.h"
    }
  ],
  "transitions": [
    {
      "from": "OK",
      "call": "ta_tinyscript_run",
      "returns": "DONE",
      "to": "DONE"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_run",
      "returns": "YIELD",
      "to": "YIELD"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_run",
      "returns": "EFFECT",
      "to": "EFFECT"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_run",
      "returns": "NOTIFY",
      "to": "NOTIFY"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_run",
      "returns": "SUSPENDED",
      "to": "SUSPENDED"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_run",
      "returns": "THROWN",
      "to": "THROWN"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_run",
      "returns": "TRAP",
      "to": "TRAP"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_run",
      "returns": "LIMIT",
      "to": "LIMIT"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_run",
      "returns": "UNSUPPORTED",
      "to": "UNSUPPORTED"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_run",
      "returns": "DONE",
      "to": "DONE"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_run",
      "returns": "YIELD",
      "to": "YIELD"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_run",
      "returns": "EFFECT",
      "to": "EFFECT"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_run",
      "returns": "NOTIFY",
      "to": "NOTIFY"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_run",
      "returns": "SUSPENDED",
      "to": "SUSPENDED"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_run",
      "returns": "THROWN",
      "to": "THROWN"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_run",
      "returns": "TRAP",
      "to": "TRAP"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_run",
      "returns": "LIMIT",
      "to": "LIMIT"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_run",
      "returns": "UNSUPPORTED",
      "to": "UNSUPPORTED"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_run",
      "returns": "DONE",
      "to": "DONE"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_run",
      "returns": "YIELD",
      "to": "YIELD"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_run",
      "returns": "EFFECT",
      "to": "EFFECT"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_run",
      "returns": "NOTIFY",
      "to": "NOTIFY"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_run",
      "returns": "SUSPENDED",
      "to": "SUSPENDED"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_run",
      "returns": "THROWN",
      "to": "THROWN"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_run",
      "returns": "TRAP",
      "to": "TRAP"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_run",
      "returns": "LIMIT",
      "to": "LIMIT"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_run",
      "returns": "UNSUPPORTED",
      "to": "UNSUPPORTED"
    },
    {
      "from": "EFFECT",
      "call": "ta_tinyscript_run",
      "returns": "EFFECT",
      "to": "EFFECT"
    },
    {
      "from": "EFFECT",
      "call": "ta_tinyscript_reply",
      "returns": "OK",
      "to": "YIELD",
      "case": "sync-reply"
    },
    {
      "from": "EFFECT",
      "call": "ta_tinyscript_reply",
      "returns": "OK",
      "to": "EFFECT",
      "case": "async-reply"
    },
    {
      "from": "EFFECT",
      "call": "ta_tinyscript_reply",
      "returns": "INVALID",
      "to": "EFFECT",
      "case": "refused"
    },
    {
      "from": "EFFECT",
      "call": "ta_tinyscript_reply",
      "returns": "LIMIT",
      "to": "EFFECT",
      "case": "refused"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_reply",
      "returns": "INVALID",
      "to": "NOTIFY",
      "case": "refused"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_reply",
      "returns": "LIMIT",
      "to": "NOTIFY",
      "case": "refused"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_reply",
      "returns": "INVALID",
      "to": "YIELD",
      "case": "refused"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_reply",
      "returns": "LIMIT",
      "to": "YIELD",
      "case": "refused"
    },
    {
      "from": "DONE",
      "call": "ta_tinyscript_reply",
      "returns": "INVALID",
      "to": "DONE",
      "case": "refused"
    },
    {
      "from": "DONE",
      "call": "ta_tinyscript_reply",
      "returns": "LIMIT",
      "to": "DONE",
      "case": "refused"
    },
    {
      "from": "THROWN",
      "call": "ta_tinyscript_reply",
      "returns": "INVALID",
      "to": "THROWN",
      "case": "refused"
    },
    {
      "from": "THROWN",
      "call": "ta_tinyscript_reply",
      "returns": "LIMIT",
      "to": "THROWN",
      "case": "refused"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_reply",
      "returns": "OK",
      "to": "YIELD",
      "case": "async-reply"
    },
    {
      "from": "DONE",
      "call": "ta_tinyscript_reply",
      "returns": "OK",
      "to": "DONE",
      "case": "async-reply"
    },
    {
      "from": "THROWN",
      "call": "ta_tinyscript_reply",
      "returns": "OK",
      "to": "THROWN",
      "case": "async-reply"
    },
    {
      "from": "DONE",
      "call": "ta_tinyscript_run_jobs",
      "returns": "OK",
      "to": "OK"
    },
    {
      "from": "DONE",
      "call": "ta_tinyscript_run_jobs",
      "returns": "DONE",
      "to": "DONE"
    },
    {
      "from": "THROWN",
      "call": "ta_tinyscript_run_jobs",
      "returns": "OK",
      "to": "OK"
    },
    {
      "from": "THROWN",
      "call": "ta_tinyscript_run_jobs",
      "returns": "DONE",
      "to": "THROWN"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_collect",
      "returns": "OK",
      "to": "YIELD"
    },
    {
      "from": "EFFECT",
      "call": "ta_tinyscript_collect",
      "returns": "OK",
      "to": "EFFECT"
    },
    {
      "from": "SUSPENDED",
      "call": "ta_tinyscript_collect",
      "returns": "OK",
      "to": "SUSPENDED"
    },
    {
      "from": "DONE",
      "call": "ta_tinyscript_collect",
      "returns": "OK",
      "to": "DONE"
    },
    {
      "from": "THROWN",
      "call": "ta_tinyscript_collect",
      "returns": "OK",
      "to": "THROWN"
    },
    {
      "from": "SUSPENDED",
      "call": "ta_tinyscript_resume",
      "returns": "OK",
      "to": "YIELD"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_call",
      "returns": "OK",
      "to": "OK"
    },
    {
      "from": "DONE",
      "call": "ta_tinyscript_call",
      "returns": "OK",
      "to": "OK"
    },
    {
      "from": "THROWN",
      "call": "ta_tinyscript_call",
      "returns": "OK",
      "to": "OK"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_call",
      "returns": "OK",
      "to": "OK"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_call",
      "returns": "OK",
      "to": "OK"
    },
    {
      "from": "DONE",
      "call": "ta_tinyscript_run",
      "returns": "DONE",
      "to": "DONE"
    },
    {
      "from": "THROWN",
      "call": "ta_tinyscript_run",
      "returns": "THROWN",
      "to": "THROWN"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_collect",
      "returns": "OK",
      "to": "NOTIFY"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_compile_run",
      "returns": "NOTIFY",
      "to": "NOTIFY"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_compile_run",
      "returns": "WAITING",
      "to": "WAITING"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_compile_run",
      "returns": "DONE",
      "to": "DONE"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_compile_run",
      "returns": "INVALID",
      "to": "INVALID"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_compile_run",
      "returns": "LIMIT",
      "to": "LIMIT"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_compile_run",
      "returns": "UNSUPPORTED",
      "to": "UNSUPPORTED"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_compile_run",
      "returns": "NOTIFY",
      "to": "NOTIFY"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_compile_run",
      "returns": "WAITING",
      "to": "WAITING"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_compile_run",
      "returns": "DONE",
      "to": "DONE"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_compile_run",
      "returns": "INVALID",
      "to": "INVALID"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_compile_run",
      "returns": "LIMIT",
      "to": "LIMIT"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_compile_run",
      "returns": "UNSUPPORTED",
      "to": "UNSUPPORTED"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_compile_reply",
      "returns": "INVALID",
      "to": "NOTIFY"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_compile_reply",
      "returns": "OK",
      "to": "WAITING"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_compile_reply",
      "returns": "INVALID",
      "to": "WAITING"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_compile_run",
      "returns": "NOTIFY",
      "to": "NOTIFY"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_compile_run",
      "returns": "WAITING",
      "to": "WAITING"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_compile_run",
      "returns": "DONE",
      "to": "DONE"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_compile_run",
      "returns": "INVALID",
      "to": "INVALID"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_compile_run",
      "returns": "LIMIT",
      "to": "LIMIT"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_compile_run",
      "returns": "UNSUPPORTED",
      "to": "UNSUPPORTED"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_run",
      "returns": "WAITING",
      "to": "WAITING"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_run",
      "returns": "WAITING",
      "to": "WAITING"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_run",
      "returns": "WAITING",
      "to": "WAITING"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_run",
      "returns": "DONE",
      "to": "DONE"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_run",
      "returns": "YIELD",
      "to": "YIELD"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_run",
      "returns": "EFFECT",
      "to": "EFFECT"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_run",
      "returns": "NOTIFY",
      "to": "NOTIFY"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_run",
      "returns": "WAITING",
      "to": "WAITING"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_run",
      "returns": "SUSPENDED",
      "to": "SUSPENDED"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_run",
      "returns": "THROWN",
      "to": "THROWN"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_run",
      "returns": "TRAP",
      "to": "TRAP"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_run",
      "returns": "LIMIT",
      "to": "LIMIT"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_run",
      "returns": "UNSUPPORTED",
      "to": "UNSUPPORTED"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_reply",
      "returns": "OK",
      "to": "WAITING",
      "case": "async-reply"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_reply",
      "returns": "INVALID",
      "to": "WAITING",
      "case": "refused"
    },
    {
      "from": "YIELD",
      "call": "ta_tinyscript_cancel",
      "returns": "OK",
      "to": "OK"
    },
    {
      "from": "EFFECT",
      "call": "ta_tinyscript_cancel",
      "returns": "OK",
      "to": "OK"
    },
    {
      "from": "NOTIFY",
      "call": "ta_tinyscript_cancel",
      "returns": "OK",
      "to": "OK"
    },
    {
      "from": "SUSPENDED",
      "call": "ta_tinyscript_cancel",
      "returns": "OK",
      "to": "OK"
    },
    {
      "from": "WAITING",
      "call": "ta_tinyscript_cancel",
      "returns": "OK",
      "to": "TRAP"
    },
    {
      "from": "OK",
      "call": "ta_tinyscript_cancel",
      "returns": "OK",
      "to": "OK"
    },
    {
      "from": "DONE",
      "call": "ta_tinyscript_cancel",
      "returns": "OK",
      "to": "DONE"
    },
    {
      "from": "THROWN",
      "call": "ta_tinyscript_cancel",
      "returns": "OK",
      "to": "THROWN"
    }
  ],
  "scenarios": [
    {
      "id": "done-number",
      "summary": "A call that returns finishes with its result.",
      "source": "export function main() { return 6 * 7; }",
      "steps": [
        {
          "step": "call",
          "expect": "OK",
          "export": "main"
        },
        {
          "step": "run",
          "expect": "DONE",
          "fuel": 10000000,
          "result": "182a"
        }
      ]
    },
    {
      "id": "fuel-yield",
      "summary": "A call that spends its fuel yields, and running again finishes the same call.",
      "source": "export function main() { let total = 0; for (let i = 0; i < 1000; i++) total += i; return total; }",
      "steps": [
        {
          "step": "call",
          "expect": "OK",
          "export": "main"
        },
        {
          "step": "run",
          "expect": "YIELD",
          "fuel": 50
        },
        {
          "step": "run",
          "expect": "DONE",
          "fuel": 10000000,
          "result": "1a00079f2c"
        }
      ]
    },
    {
      "id": "sync-request",
      "summary": "A request parks the call on EFFECT with its frame; a value reply resumes it.",
      "source": "import { request } from \"tinyscript:host\"; export function main() { return request(\"catalog.price\", [\"sku-1\"]) * 3; }",
      "steps": [
        {
          "step": "call",
          "expect": "OK",
          "export": "main"
        },
        {
          "step": "run",
          "expect": "EFFECT",
          "fuel": 10000000,
          "message": "8400016d636174616c6f672e70726963658165736b752d31"
        },
        {
          "step": "reply",
          "expect": "OK",
          "frame": "8302010e"
        },
        {
          "step": "run",
          "expect": "DONE",
          "fuel": 10000000,
          "result": "182a"
        }
      ]
    },
    {
      "id": "stale-reply",
      "summary": "A reply to another id is refused and leaves the request parked.",
      "source": "import { request } from \"tinyscript:host\"; export function main() { return request(\"catalog.price\", [\"sku-1\"]) * 3; }",
      "steps": [
        {
          "step": "call",
          "expect": "OK",
          "export": "main"
        },
        {
          "step": "run",
          "expect": "EFFECT",
          "fuel": 10000000,
          "message": "8400016d636174616c6f672e70726963658165736b752d31"
        },
        {
          "step": "reply",
          "expect": "INVALID",
          "frame": "8302020e"
        },
        {
          "step": "reply",
          "expect": "OK",
          "frame": "8302010e"
        },
        {
          "step": "run",
          "expect": "DONE",
          "fuel": 10000000,
          "result": "182a"
        }
      ]
    },
    {
      "id": "thrown-reply",
      "summary": "A thrown reply throws its error where the program asked, and nothing catches it.",
      "source": "import { request } from \"tinyscript:host\"; export function main() { return request(\"catalog.price\", [\"sku-1\"]) * 3; }",
      "steps": [
        {
          "step": "call",
          "expect": "OK",
          "export": "main"
        },
        {
          "step": "run",
          "expect": "EFFECT",
          "fuel": 10000000,
          "message": "8400016d636174616c6f672e70726963658165736b752d31"
        },
        {
          "step": "reply",
          "expect": "OK",
          "frame": "830301a2646e616d656a52616e67654572726f72676d657373616765686e6f207072696365"
        },
        {
          "step": "run",
          "expect": "THROWN",
          "fuel": 10000000,
          "thrown": "RangeError"
        }
      ]
    },
    {
      "id": "notification",
      "summary": "A notification pauses the call on NOTIFY with its frame, and running again goes on; it takes no reply.",
      "source": "import { notify } from \"tinyscript:host\"; export function main() { notify(\"audit.paid\", [\"order-7\"]); return 1; }",
      "steps": [
        {
          "step": "call",
          "expect": "OK",
          "export": "main"
        },
        {
          "step": "run",
          "expect": "NOTIFY",
          "fuel": 10000000,
          "message": "83046a61756469742e7061696481676f726465722d37"
        },
        {
          "step": "run",
          "expect": "DONE",
          "fuel": 10000000,
          "result": "01"
        }
      ]
    },
    {
      "id": "generator-next",
      "summary": "A generator suspends at its yield, and a next resume sends the yield's value.",
      "source": "export function* main() { const quantity = yield \"quantity?\"; return quantity * 2; }",
      "steps": [
        {
          "step": "call",
          "expect": "OK",
          "export": "main"
        },
        {
          "step": "run",
          "expect": "SUSPENDED",
          "fuel": 10000000
        },
        {
          "step": "resume",
          "expect": "OK",
          "kind": "NEXT",
          "value": "15"
        },
        {
          "step": "run",
          "expect": "DONE",
          "fuel": 10000000,
          "result": "182a"
        }
      ]
    },
    {
      "id": "generator-throw",
      "summary": "A throw resume throws its value at the yield, where a catch sees it.",
      "source": "export function* main() { try { yield 1; return 0; } catch (error) { return error.code; } }",
      "steps": [
        {
          "step": "call",
          "expect": "OK",
          "export": "main"
        },
        {
          "step": "run",
          "expect": "SUSPENDED",
          "fuel": 10000000
        },
        {
          "step": "resume",
          "expect": "OK",
          "kind": "THROW",
          "value": "a164636f646507"
        },
        {
          "step": "run",
          "expect": "DONE",
          "fuel": 10000000,
          "result": "07"
        }
      ]
    },
    {
      "id": "generator-return",
      "summary": "A return resume finishes the generator with its value.",
      "source": "export function* main() { yield 1; return 2; }",
      "steps": [
        {
          "step": "call",
          "expect": "OK",
          "export": "main"
        },
        {
          "step": "run",
          "expect": "SUSPENDED",
          "fuel": 10000000
        },
        {
          "step": "resume",
          "expect": "OK",
          "kind": "RETURN",
          "value": "09"
        },
        {
          "step": "run",
          "expect": "DONE",
          "fuel": 10000000,
          "result": "09"
        }
      ]
    },
    {
      "id": "cancel-yield",
      "summary": "Cancel unwinds a call its fuel stopped; the session takes the next call.",
      "source": "export function main() { let total = 0; for (let i = 0; i < 1000; i++) total += i; return total; }",
      "steps": [
        {
          "step": "call",
          "expect": "OK",
          "export": "main"
        },
        {
          "step": "run",
          "expect": "YIELD",
          "fuel": 50
        },
        {
          "step": "cancel",
          "expect": "OK"
        },
        {
          "step": "call",
          "expect": "OK",
          "export": "main"
        },
        {
          "step": "run",
          "expect": "DONE",
          "fuel": 10000000,
          "result": "1a00079f2c"
        }
      ]
    },
    {
      "id": "cancel-effect",
      "summary": "Cancel unwinds a call parked on a request, whose reply is then refused; the next request has the next id.",
      "source": "import { request } from \"tinyscript:host\"; export function main() { return request(\"catalog.price\", [\"sku-1\"]) * 3; }",
      "steps": [
        {
          "step": "call",
          "expect": "OK",
          "export": "main"
        },
        {
          "step": "run",
          "expect": "EFFECT",
          "fuel": 10000000,
          "message": "8400016d636174616c6f672e70726963658165736b752d31"
        },
        {
          "step": "cancel",
          "expect": "OK"
        },
        {
          "step": "reply",
          "expect": "INVALID",
          "frame": "8302010e"
        },
        {
          "step": "call",
          "expect": "OK",
          "export": "main"
        },
        {
          "step": "run",
          "expect": "EFFECT",
          "fuel": 10000000,
          "message": "8400026d636174616c6f672e70726963658165736b752d31"
        },
        {
          "step": "reply",
          "expect": "OK",
          "frame": "8302020e"
        },
        {
          "step": "run",
          "expect": "DONE",
          "fuel": 10000000,
          "result": "182a"
        }
      ]
    },
    {
      "id": "thrown",
      "summary": "A call that throws finishes THROWN with the exception.",
      "source": "export function main() { throw new RangeError(\"declined\"); }",
      "steps": [
        {
          "step": "call",
          "expect": "OK",
          "export": "main"
        },
        {
          "step": "run",
          "expect": "THROWN",
          "fuel": 10000000,
          "thrown": "RangeError"
        }
      ]
    }
  ]
};

