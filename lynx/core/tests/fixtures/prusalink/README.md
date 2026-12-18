These fixtures are SYNTHETIC. They were built by hand from the PrusaLink OpenAPI spec
(https://raw.githubusercontent.com/prusa3d/Prusa-Link-Web/master/spec/openapi.yaml: field names, state enums,
example values) and from Prusa-Firmware-Buddy's src/state/printer_state.cpp (FINISHED and STOPPED carry no job
object). They are not recorded traffic. Each file holds `polls`: one entry per poll, `{"status": GET
/api/v1/status, "job": GET /api/v1/job or null for 204}`, or `null` for a poll the printer did not answer.
Replace them with recordings from lynx/core/tools/prusalink_record.py once a printer is available.
