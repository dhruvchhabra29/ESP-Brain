#!/usr/bin/env python3
"""Experimental host-side session buffer and manual JSON handoff helper.

The default keeps data in process memory and does not restore records from the
ESP vault. Use scoped clients in ``clients/`` for reviewed device contributions
and context retrieval. The optional legacy UART save path is unscoped and is
not suitable for private or production memory.
"""

import json
import uuid
import time
import hashlib
import subprocess
import threading
import atexit
from pathlib import Path
from datetime import datetime
from typing import Any, Dict, List, Optional
from dataclasses import dataclass, asdict, field

# ═══════════════════════════════════════════════════════════════
# CONFIG
# ═══════════════════════════════════════════════════════════════

BRAIN_SCRIPT = Path(__file__).parent / "brain.py"
AUTO_SAVE_INTERVAL = 30  # seconds

# ═══════════════════════════════════════════════════════════════
# DATA MODELS
# ═══════════════════════════════════════════════════════════════

@dataclass
class AgentMessage:
    role: str
    content: str
    timestamp: str = field(default_factory=lambda: datetime.now().isoformat())
    metadata: Dict = field(default_factory=dict)

@dataclass
class AgentState:
    agent_id: str
    session_id: str
    agent_type: str = "custom"
    model: str = ""
    system_prompt: str = ""
    messages: List[AgentMessage] = field(default_factory=list)
    tools_used: List[str] = field(default_factory=list)
    decisions: List[str] = field(default_factory=list)
    facts_learned: List[str] = field(default_factory=list)
    context_summary: str = ""
    created_at: str = field(default_factory=lambda: datetime.now().isoformat())
    updated_at: str = field(default_factory=lambda: datetime.now().isoformat())
    tags: List[str] = field(default_factory=list)

    def to_json(self) -> str:
        self.updated_at = datetime.now().isoformat()
        return json.dumps(asdict(self), ensure_ascii=False)

    @classmethod
    def from_json(cls, data: str) -> 'AgentState':
        d = json.loads(data)
        d['messages'] = [AgentMessage(**m) for m in d.get('messages', [])]
        return cls(**d)

# ═══════════════════════════════════════════════════════════════
# BRAIN COMMUNICATION
# ═══════════════════════════════════════════════════════════════

class BrainClient:
    def __init__(self, brain_script: Path = BRAIN_SCRIPT, mock: bool = False, port: str = None):
        self.brain_script = brain_script
        self.mock = mock
        self.port = port
        # Auto-detect Python interpreter
        import sys
        self._python = sys.executable
    
    def _run(self, *args) -> str:
        if self.mock:
            # Mock responses for testing without hardware
            if args[0] == "--find":
                return "MATCH test123 abc123 100"
            elif args[0] == "--summary":
                return "Mock summary of agent session"
            elif args[0] == "remember":
                return "mock_note_id"
            return "mock_response"
        
        command = [self._python, str(self.brain_script)]
        if self.port:
            command.extend(["--port", self.port])
        command.extend(args)
        result = subprocess.run(
            command,
            capture_output=True, text=True, timeout=30
        )
        if result.returncode != 0:
            raise RuntimeError(f"Brain error: {result.stderr}")
        return result.stdout.strip()
    
    def save_note(self, project: str, note_id: str, content: str) -> str:
        self._run("remember", json.dumps({"project": project, "id": note_id, "content": content}))
        return note_id
    
    def search(self, query: str) -> str:
        return self._run("--find", query)
    
    def get_summary(self) -> str:
        raise NotImplementedError("Session summarization is not implemented by this legacy helper")

# ═══════════════════════════════════════════════════════════════
# AUTO-MEMORY MANAGER
# ═══════════════════════════════════════════════════════════════

class AutoMemory:
    """In-process session buffer with explicit JSON export/import.

    This is not a durable ESP Brain client. ``auto_save=True`` opts into the
    legacy unscoped UART writer and must not be used for private data.
    """
    
    def __init__(
        self,
        agent_id: str,
        session_id: str,
        agent_type: str = "custom",
        model: str = "",
        system_prompt: str = "",
        brain_script: Path = BRAIN_SCRIPT,
        auto_save_interval: int = AUTO_SAVE_INTERVAL,
        port: str = None,
        mock: bool = False,
        auto_save: bool = False
    ):
        self.agent_id = agent_id
        self.session_id = session_id
        self.agent_type = agent_type
        self.model = model
        self.system_prompt = system_prompt
        
        self.brain = BrainClient(brain_script, mock=mock, port=port)
        self.project = f"agent-{agent_id}"
        self.note_id = f"session-{session_id}"
        
        # Session state
        self.state = AgentState(
            agent_id=agent_id,
            session_id=session_id,
            agent_type=agent_type,
            model=model,
            system_prompt=system_prompt
        )
        
        # Auto-save thread
        self._save_thread = None
        self._running = False
        self.auto_save_interval = auto_save_interval
        
        if auto_save:
            self._start_auto_save()
            atexit.register(self.save)
    
    def _start_auto_save(self):
        self._running = True
        self._save_thread = threading.Thread(target=self._auto_save_loop, daemon=True)
        self._save_thread.start()
    
    def _auto_save_loop(self):
        while self._running:
            time.sleep(self.auto_save_interval)
            if self._running:
                self.save()
    
    # ═══════════════════════════════════════════════════════════════
    # PUBLIC API
    # ══════════════════════════════════════════════════════════════
    
    def add_message(self, role: str, content: str, metadata: Dict = None):
        msg = AgentMessage(role=role, content=content, metadata=metadata or {})
        self.state.messages.append(msg)
    
    def add_user_message(self, content: str, metadata: Dict = None):
        self.add_message("user", content, metadata)
    
    def add_assistant_message(self, content: str, metadata: Dict = None):
        self.add_message("assistant", content, metadata)
    
    def add_system_message(self, content: str, metadata: Dict = None):
        self.add_message("system", content, metadata)
    
    def add_tool_call(self, tool_name: str, args: Dict, result: Any):
        self.state.tools_used.append(tool_name)
        self.add_message("tool", f"{tool_name}({json.dumps(args)}) -> {result}", {
            "tool": tool_name, "args": args, "result": str(result)[:500]
        })
    
    def record_decision(self, decision: str, reasoning: str = ""):
        entry = f"{decision}"
        if reasoning:
            entry += f" | Reason: {reasoning}"
        self.state.decisions.append(entry)
    
    def learn_fact(self, fact: str, source: str = ""):
        entry = fact
        if source:
            entry += f" (source: {source})"
        self.state.facts_learned.append(entry)
    
    def add_tag(self, tag: str):
        if tag not in self.state.tags:
            self.state.tags.append(tag)
    
    def get_context(self, max_messages: int = 20) -> List[Dict]:
        msgs = self.state.messages[-max_messages:]
        return [{"role": m.role, "content": m.content} for m in msgs]
    
    def get_full_context(self) -> Dict:
        return {
            "agent_id": self.agent_id,
            "session_id": self.session_id,
            "agent_type": self.agent_type,
            "model": self.model,
            "system_prompt": self.system_prompt,
            "messages": [{"role": m.role, "content": m.content, "timestamp": m.timestamp, "metadata": m.metadata} for m in self.state.messages],
            "tools_used": self.state.tools_used,
            "decisions": self.state.decisions,
            "facts_learned": self.state.facts_learned,
            "context_summary": self.state.context_summary,
            "tags": self.state.tags,
            "created_at": self.state.created_at,
            "updated_at": self.state.updated_at
        }
    
    def save(self):
        """Use the legacy unscoped UART writer; prefer reviewed scoped clients."""
        try:
            content = self.state.to_json()
            self.brain.save_note(self.project, self.note_id, content)
            print(f"Saved session {self.session_id} through the legacy UART interface")
        except Exception as e:
            print(f"⚠️  Save failed: {e}")
    
    def shift_to(self, new_session_id: str, new_agent_id: str = None) -> 'AutoMemory':
        """Copy in-process state to another session object; does not persist it."""
        
        new_memory = AutoMemory(
            agent_id=new_agent_id or self.agent_id,
            session_id=new_session_id,
            agent_type=self.agent_type,
            model=self.model,
            system_prompt=self.system_prompt,
            mock=self.brain.mock
        )
        
        new_memory.state = AgentState(
            agent_id=new_agent_id or self.agent_id,
            session_id=new_session_id,
            agent_type=self.agent_type,
            model=self.model,
            system_prompt=self.system_prompt,
            messages=self.state.messages.copy(),
            tools_used=self.state.tools_used.copy(),
            decisions=self.state.decisions.copy(),
            facts_learned=self.state.facts_learned.copy(),
            context_summary=self.state.context_summary,
            tags=self.state.tags.copy(),
            created_at=self.state.created_at,
            updated_at=datetime.now().isoformat()
        )
        
        return new_memory
    
    def export_for_handoff(self) -> str:
        return json.dumps(self.get_full_context(), indent=2)
    
    @classmethod
    def import_handoff(cls, json_str: str, new_session_id: str = None) -> 'AutoMemory':
        data = json.loads(json_str)
        memory = cls(
            agent_id=data["agent_id"],
            session_id=new_session_id or data["session_id"],
            agent_type=data.get("agent_type", "custom"),
            model=data.get("model", ""),
            system_prompt=data.get("system_prompt", "")
        )
        memory.state.messages = [AgentMessage(**m) for m in data.get("messages", [])]
        memory.state.tools_used = data.get("tools_used", [])
        memory.state.decisions = data.get("decisions", [])
        memory.state.facts_learned = data.get("facts_learned", [])
        memory.state.context_summary = data.get("context_summary", "")
        memory.state.tags = data.get("tags", [])
        return memory

# ═══════════════════════════════════════════════════════════════
# FRAMEWORK INTEGRATIONS
# ═══════════════════════════════════════════════════════════════

class LangChainMemory:
    """Thin convenience wrapper; framework compatibility is not validated."""
    
    def __init__(self, agent_id: str, session_id: str, **kwargs):
        self.memory = AutoMemory(agent_id, session_id, agent_type="langchain", **kwargs)
    
    @property
    def chat_memory(self):
        return self.memory
    
    def add_user_message(self, message: str):
        self.memory.add_user_message(message)
    
    def add_ai_message(self, message: str):
        self.memory.add_assistant_message(message)
    
    def load_memory_variables(self, inputs: Dict) -> Dict:
        return {"history": self.memory.get_context()}

class CrewAIMemory:
    """Thin convenience wrapper; framework compatibility is not validated."""
    
    def __init__(self, agent_id: str, session_id: str, **kwargs):
        self.memory = AutoMemory(agent_id, session_id, agent_type="crewai", **kwargs)
    
    def save_task_output(self, task_id: str, output: str):
        self.memory.add_assistant_message(f"Task {task_id}: {output}")
        self.memory.record_decision(f"Completed task {task_id}")

class AutoGenMemory:
    """Thin convenience wrapper; framework compatibility is not validated."""
    
    def __init__(self, agent_id: str, session_id: str, **kwargs):
        self.memory = AutoMemory(agent_id, session_id, agent_type="autogen", **kwargs)
    
    def add_message(self, role: str, content: str):
        self.memory.add_message(role, content)

# ═══════════════════════════════════════════════════════════════
# QUICK START HELPERS
# ═══════════════════════════════════════════════════════════════

def create_memory(agent_id: str, session_id: str = None, **kwargs) -> AutoMemory:
    """Quick memory creation with auto-generated session ID"""
    if session_id is None:
        session_id = f"sess-{uuid.uuid4().hex[:8]}"
    return AutoMemory(agent_id=agent_id, session_id=session_id, **kwargs)

def shift_agent(memory: AutoMemory, new_session_id: str = None, new_agent_id: str = None) -> AutoMemory:
    """Shift agent to new session - one-liner"""
    if new_session_id is None:
        new_session_id = f"sess-{uuid.uuid4().hex[:8]}"
    return memory.shift_to(new_session_id, new_agent_id)

def backup_all_agents(agent_memories: List[AutoMemory], backup_path: str):
    """Write a plaintext local JSON export; this function does not encrypt it."""
    backup = {
        "timestamp": datetime.now().isoformat(),
        "agents": [m.export_for_handoff() for m in agent_memories]
    }
    Path(backup_path).write_text(json.dumps(backup, indent=2))
    print(f"💾 Backed up {len(agent_memories)} agents to {backup_path}")

def restore_agents(backup_path: str) -> List[AutoMemory]:
    """Restore agents from backup"""
    data = json.loads(Path(backup_path).read_text())
    agents = []
    for agent_json in data["agents"]:
        agent = AutoMemory.import_handoff(agent_json)
        agents.append(agent)
    print(f"🔄 Restored {len(agents)} agents from {backup_path}")
    return agents

# ═══════════════════════════════════════════════════════════════
# DEMO
# ═══════════════════════════════════════════════════════════════

if __name__ == "__main__":
    print("🧠 ESP-Brain Agent Memory Demo")
    print("=" * 50)
    
    # Create agent memory
    memory = create_memory("researcher", "demo-session")
    
    # Simulate agent conversation
    memory.add_user_message("Research transformer architectures for NLP")
    memory.add_assistant_message("Transformers use self-attention mechanisms...")
    memory.add_tool_call("search_papers", {"query": "transformer NLP"}, "Found 47 papers")
    memory.record_decision("Focus on BERT and GPT architectures", "Best for our use case")
    memory.learn_fact("BERT outperforms on small datasets", "paper_2024_001")
    memory.add_tag("nlp")
    memory.add_tag("transformers")
    
    # Get context for LLM
    context = memory.get_context()
    print(f"\n📋 Context for LLM ({len(context)} messages):")
    for msg in context:
        print(f"  {msg['role']}: {msg['content'][:60]}...")
    
    # Show full context
    full = memory.get_full_context()
    print(f"\n📊 Session Summary:")
    print(f"  Messages: {len(full['messages'])}")
    print(f"  Tools used: {full['tools_used']}")
    print(f"  Decisions: {len(full['decisions'])}")
    print(f"  Facts learned: {len(full['facts_learned'])}")
    print(f"  Tags: {full['tags']}")
    
    # Demo shift
    print("\n🔄 Shifting to new session...")
    new_memory = memory.shift_to("session-002", "researcher-v2")
    print(f"New session: {new_memory.session_id}")
    print(f"Messages preserved: {len(new_memory.state.messages)}")
    
    print("\n✅ Demo complete!")
