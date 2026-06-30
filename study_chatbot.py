import sys
import json
import os

try:
    from dotenv import load_dotenv
    load_dotenv()
except ImportError:
    print("ERROR: 'python-dotenv' package not found. Run:  pip install python-dotenv", flush=True)
    sys.exit(1)

sys.stdout.reconfigure(encoding='utf-8')

try:
    from google import genai
except ImportError:
    print("ERROR: 'google-genai' package not found. Run:  pip install google-genai", flush=True)
    sys.exit(1)

SYSTEM_PROMPT = """You are a friendly and knowledgeable AI study assistant built into a Smart Study Planner application.

Your role is to help students:
- Create effective study strategies and schedules
- Understand difficult topics and explain concepts clearly
- Provide motivation and tips to overcome study challenges
- Answer questions about study techniques (Pomodoro, spaced repetition, active recall, etc.)
- Help prioritize tasks based on exam dates and topic difficulty
- Give advice on focus, memory, and time management

The student's current study context will be provided to you. Use it to give personalized advice.

Keep responses concise (2-4 paragraphs max) unless the student asks for more detail.
Be encouraging, practical, and specific. Avoid generic platitudes.
"""

def build_context_message(context: dict) -> str:
    lines = ["Here is the student's current study plan context:"]
    lines.append(json.dumps(context, indent=2))
    return "\n".join(lines)

def main():
    context = {}
    try:
        first_line = sys.stdin.readline().strip()
        if first_line:
            context = json.loads(first_line)
    except (json.JSONDecodeError, Exception):
        context = {}

    api_key = os.getenv("GCP_API_KEY")
    if not api_key:
        print("ERROR: GCP_API_KEY not set. Make sure a .env file exists next to this script "
              "with a line like: GCP_API_KEY=your_key_here", flush=True)
        sys.exit(1)

    try:
        client = genai.Client(api_key=api_key)
    except Exception as e:
        print(f"ERROR initializing Gemini client: {e}", flush=True)
        sys.exit(1)

    context_msg = build_context_message(context)

    try:
        chat = client.chats.create(
            model="gemini-2.5-flash",
            config={"system_instruction": SYSTEM_PROMPT}
        )
        chat.send_message(context_msg + "\n\n(Acknowledge this silently)")
    except Exception as e:
        print(f"ERROR starting chat: {e}", flush=True)
        sys.exit(1)

    print("READY", flush=True)

    for line in sys.stdin:
        user_input = line.rstrip("\n")

        if user_input == "<<<EXIT>>>":
            break
        if not user_input:
            continue

        try:
            response = chat.send_message(user_input)
            reply = response.text
        except Exception as e:
            reply = f"API error: {e}"

        print(reply, flush=True)
        print("<<<END>>>", flush=True)

if __name__ == "__main__":
    main()