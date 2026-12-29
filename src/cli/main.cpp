#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "core/repo.h"

namespace {

void printUsage(std::ostream& out)
{
	out <<
	    "mcvc - chunk-based version control for Minecraft saves\n"
	    "\n"
	    "Usage: mcvc <command> [options]\n"
	    "\n"
	    "Commands:\n"
	    "  init [path]              Create a repository in a world folder\n"
	    "  status [--refresh]       Show staged/unstaged/untracked chunks\n"
	    "  add [chunk...] [--refresh] Stage chunks (all, or by key like\n"
	    "                           minecraft:overworld/0/0)\n"
	    "  commit -m <msg>          Commit the staged chunks\n"
	    "  log [--oneline]          Show commit history\n"
	    "  diff [--staged] [--blocks] [--refresh]\n"
	    "                           Show chunk-level (or block-level) changes\n"
	    "  checkout <rev> [-b name] [--force]\n"
	    "                           Restore the world to a commit/branch\n"
	    "  branch [-l] [name [start]] List or create branches\n"
	    "  show <rev>               Show a commit and its chunk list\n"
	    "\n"
	    "Options:\n"
	    "  -m, --message <msg>      Commit message\n"
	    "  -b <name>                Create and switch to a new branch\n"
	    "  --staged, --cached       Compare index against HEAD\n"
	    "  --blocks                 Show block-level changes in diff\n"
	    "  --oneline                One line per commit\n"
	    "  --refresh                Ignore the working-tree cache\n"
	    "  --force                  Overwrite uncommitted changes on checkout\n"
	    "  -h, --help               Show this help\n";
}

struct ParsedArgs {
	std::string command;
	std::vector<std::string> positionals;
	std::string message;
	std::string newBranch;
	std::string rev;
	bool oneline = false;
	bool staged = false;
	bool blocks = false;
	bool refresh = false;
	bool force = false;
	bool help = false;
};

bool parseArgs(int argc, char* argv[], ParsedArgs& parsed, std::ostream& err)
{
	if (argc < 2) {
		err << "mcvc: missing command (try --help)\n";
		return false;
	}

	parsed.command = argv[1];
	bool positionalOnly = false;

	for (int i = 2; i < argc; ++i) {
		const std::string arg = argv[i];

		if (!positionalOnly && arg == "--")
			positionalOnly = true;
		else if (!positionalOnly && (arg == "-h" || arg == "--help"))
			parsed.help = true;
		else if (!positionalOnly && (arg == "-m" || arg == "--message")) {
			if (i + 1 >= argc) {
				err << "mcvc: " << arg << " requires a value\n";
				return false;
			}
			parsed.message = argv[++i];
		} else if (!positionalOnly && arg.rfind("--message=", 0) == 0)
			parsed.message = arg.substr(10);
		else if (!positionalOnly && arg == "-b") {
			if (i + 1 >= argc) {
				err << "mcvc: -b requires a value\n";
				return false;
			}
			parsed.newBranch = argv[++i];
		} else if (!positionalOnly && arg == "--oneline")
			parsed.oneline = true;
		else if (!positionalOnly && (arg == "--staged" || arg == "--cached"))
			parsed.staged = true;
		else if (!positionalOnly && arg == "--blocks")
			parsed.blocks = true;
		else if (!positionalOnly && arg == "--refresh")
			parsed.refresh = true;
		else if (!positionalOnly && arg == "--force")
			parsed.force = true;
		else if (!positionalOnly && arg.size() > 2 && arg[0] == '-' && arg[1] == '-') {
			err << "mcvc: unknown option: " << arg << '\n';
			return false;
		} else
			parsed.positionals.push_back(arg);
	}
	return true;
}

} // namespace

int main(int argc, char* argv[])
{
	ParsedArgs parsed;
	if (!parseArgs(argc, argv, parsed, std::cerr))
		return 2;

	if (parsed.help) {
		printUsage(std::cout);
		return 0;
	}

	const std::string& cmd = parsed.command;

	if (cmd == "help" || cmd == "--help" || cmd == "-h") {
		printUsage(std::cout);
		return 0;
	}

	if (cmd == "init")
		return mcvc::cmdInit(parsed.positionals, std::cout, std::cerr);

	// All remaining commands need an open repository.
	mcvc::Repository repo;
	std::string error;
	if (!mcvc::openRepository(std::filesystem::current_path(), repo, error)) {
		std::cerr << "mcvc: " << error << '\n';
		return 1;
	}

	if (cmd == "status")
		return mcvc::cmdStatus(repo, parsed.refresh, std::cout);
	if (cmd == "add")
		return mcvc::cmdAdd(repo, parsed.positionals, parsed.refresh, std::cout);
	if (cmd == "commit") {
		if (parsed.message.empty()) {
			std::cerr << "mcvc commit: -m/--message is required\n";
			return 2;
		}
		return mcvc::cmdCommit(repo, parsed.message, std::cout);
	}
	if (cmd == "log")
		return mcvc::cmdLog(repo, parsed.oneline, std::cout);
	if (cmd == "diff")
		return mcvc::cmdDiff(repo, parsed.staged, parsed.blocks, parsed.refresh, std::cout);
	if (cmd == "checkout") {
		if (parsed.positionals.empty()) {
			std::cerr << "mcvc checkout: missing revision\n";
			return 2;
		}
		return mcvc::cmdCheckout(repo, parsed.positionals[0], parsed.newBranch,
		                         parsed.force, std::cout);
	}
	if (cmd == "branch")
		return mcvc::cmdBranch(repo, parsed.positionals, std::cout);
	if (cmd == "show") {
		if (parsed.positionals.empty()) {
			std::cerr << "mcvc show: missing revision\n";
			return 2;
		}
		return mcvc::cmdShow(repo, parsed.positionals[0], std::cout);
	}

	std::cerr << "mcvc: unknown command: " << cmd << " (try --help)\n";
	return 2;
}
