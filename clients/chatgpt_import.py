"""Preview or submit explicitly selected excerpts from a local conversation export."""

import json
from pathlib import Path

if __package__:
    from .import_report import REPORT_ERRORS, deliver, from_inputs, json_file, parser_for, stable_request
else:
    from import_report import REPORT_ERRORS, deliver, from_inputs, json_file, parser_for, stable_request


EXPORT_LIMIT = 64 * 1024 * 1024


def object_list(data):
    if isinstance(data, dict):
        data = data.get("conversations")
    if not isinstance(data, list) or any(not isinstance(item, dict) for item in data):
        raise ValueError("Expected a conversation list or an object with a conversations list")
    return data


def active_nodes(conversation, mapping):
    current = conversation.get("current_node")
    if current is None:
        return list(mapping)
    nodes = []
    seen = set()
    while current is not None:
        if not isinstance(current, str) or current in seen or not isinstance(mapping.get(current), dict):
            raise ValueError("Invalid active conversation branch")
        nodes.append(current)
        seen.add(current)
        current = mapping[current].get("parent")
    return list(reversed(nodes))


def parse_chatgpt_export(path, selection=None):
    conversations = object_list(json_file(path, EXPORT_LIMIT))
    if selection is not None:
        chosen = set(selection)
        conversations = [item for item in conversations if isinstance(item.get("id"), str) and item["id"] in chosen]
        if {item["id"] for item in conversations} != chosen:
            raise ValueError("A selected conversation ID was not found")
    messages = []
    for conversation in conversations:
        mapping = conversation.get("mapping")
        identity = conversation.get("id")
        if not isinstance(mapping, dict) or not isinstance(identity, str) or len(identity) > 128:
            raise ValueError("Invalid selected conversation")
        for node in active_nodes(conversation, mapping):
            item = mapping[node]
            message = item.get("message") if isinstance(item, dict) else None
            if not isinstance(message, dict):
                continue
            metadata = message.get("metadata")
            if isinstance(metadata, dict) and metadata.get("is_visually_hidden_from_conversation"):
                continue
            author, content = message.get("author"), message.get("content")
            role = author.get("role") if isinstance(author, dict) else None
            parts = content.get("parts") if isinstance(content, dict) else None
            if role not in ("assistant", "user") or not isinstance(parts, list):
                continue
            excerpt = "\n".join(part for part in parts if isinstance(part, str) and part.strip()).strip()
            if excerpt:
                messages.append((identity, node, role, excerpt))
    return messages


def select_messages(messages):
    for index, (_, _, role, text) in enumerate(messages):
        preview = json.dumps(text[:100], ensure_ascii=True)
        print(f"[{index}] {role} {preview}")
    choice = input("Select message indices separated by commas, or enter none. ").strip()
    if not choice or choice.lower() == "none":
        return []
    if choice.lower() == "all":
        raise ValueError("Select individual message indices")
    try:
        indices = [int(value) for value in choice.split(",")]
    except ValueError as error:
        raise ValueError("Invalid message selection") from error
    if len(set(indices)) != len(indices) or any(not 0 <= value < len(messages) for value in indices):
        raise ValueError("Invalid message selection")
    return [messages[value] for value in indices]


def create_chatgpt_report(args, messages):
    initial = {
        "progress": [f"{role}: {text}" for _, _, role, text in messages],
        "evidence": [f"chatgpt:{conversation}:{node}" for conversation, node, _, _ in messages],
    }
    report = from_inputs(
        args, "chatgpt-import", "ChatGPT conversation excerpts",
        "Only selected user and assistant text was imported. Attachments and tool messages were skipped.",
        "The excerpts are reported conversation text. Their claims require independent verification.", initial,
    )
    return stable_request(report, "chatgpt")


def main():
    parser = parser_for(__doc__)
    parser.add_argument("--export-file", type=Path, required=True)
    parser.add_argument("--conversation-ids", nargs="+", help="Restrict to matching conversation IDs")
    parser.add_argument("--interactive", action="store_true", help="Choose specific messages before preview or submission")
    args = parser.parse_args()
    if not args.interactive and not args.conversation_ids:
        parser.error("Select --conversation-ids or --interactive")
    try:
        messages = parse_chatgpt_export(args.export_file, args.conversation_ids)
        if args.interactive:
            messages = select_messages(messages)
        if not messages:
            print("No messages selected")
            return
        deliver(args, create_chatgpt_report(args, messages))
    except (REPORT_ERRORS + (EOFError,)) as error:
        parser.exit(1, f"ChatGPT import failed: {error}\n")


if __name__ == "__main__":
    main()
