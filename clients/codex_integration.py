"""Prepare a reviewed Codex session report from explicitly supplied fields."""

if __package__:
    from .import_report import REPORT_ERRORS, deliver, from_inputs, parser_for, stable_request
else:
    from import_report import REPORT_ERRORS, deliver, from_inputs, parser_for, stable_request


def create_codex_report(args):
    report = from_inputs(
        args, "codex", "Codex session report",
        "Only the supplied Codex session report was imported.",
        "The selected report may omit parts of the task.",
    )
    return stable_request(report, "codex", args.session_id)


def main():
    parser = parser_for(__doc__)
    parser.add_argument("--session-id", help="Optional stable session reference for the report ID")
    args = parser.parse_args()
    try:
        deliver(args, create_codex_report(args))
    except REPORT_ERRORS as error:
        parser.exit(1, f"Codex contribution failed: {error}\n")


if __name__ == "__main__":
    main()
