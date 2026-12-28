#include "compiler_iface.h"
#include <getopt.h>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

// Ounce2NX change: --o2n-id prints the source this binary was built from:
// scripts/build-shader-tools.sh writes source/o2n_id.h with uam's commit and
// the hash of tools/shaders/uam/o2n-uam.patch (its stamp). Shader pack builds
// keep each compiled shader with it (tools/shaders/o2n_shbuild.py), so a new
// uam compiles again only the shaders its changes reach
// (tools/shaders/uam/changes.json). A build without the header prints
// nothing and exits with 1.
#if defined(__has_include)
#if __has_include("o2n_id.h")
#include "o2n_id.h"
#endif
#endif
#ifndef O2N_UAM_ID
#define O2N_UAM_ID ""
#endif

static int usage(const char* prog)
{
	fprintf(stderr,
		"Usage: %s [options] file\n"
		"Options:\n"
		"  -o, --out=<file>   Specifies the output deko3d shader module file (.dksh)\n"
		"  -r, --raw=<file>   Specifies the file to which output raw Maxwell bytecode\n"
		"  -t, --tgsi=<file>  Specifies the file to which output intermediary TGSI code\n"
		"  -s, --stage=<name> Specifies the pipeline stage of the shader\n"
		"                     (vert, tess_ctrl, tess_eval, geom, frag, comp)\n"
		"  -v, --version      Displays version information\n"
		"  --o2n-id           Displays the source identity (Ounce2NX)\n"
		, prog);
	return EXIT_FAILURE;
}

// P3R change: --serve compiles one shader after another without starting anew. Standard input: u32 stage (0 vert, 1 tess_ctrl, 2 tess_eval,
// 3 geom, 4 frag, 5 comp), u32 registers at most (0: uam's own), u32 length, the GLSL. Standard output: u32 0 and u32 length and the
// module, or u32 1 and u32 0. What the compiler has to say goes to standard error. The end of the input ends it.
static int serve()
{
#ifdef _WIN32
	_setmode(_fileno(stdin), _O_BINARY);
	_setmode(_fileno(stdout), _O_BINARY);
#endif
	static const pipeline_stage stages[6] = { pipeline_stage_vertex, pipeline_stage_tess_ctrl, pipeline_stage_tess_eval,
		pipeline_stage_geometry, pipeline_stage_fragment, pipeline_stage_compute };
	unsigned int head[3];
	while (fread(head, 4, 3, stdin) == 3)
	{
		if (head[0] > 5 || head[2] > (64u << 20))
			return EXIT_FAILURE;
		std::vector<char> glsl(head[2] + 1, 0);
		if (fread(glsl.data(), 1, head[2], stdin) != head[2])
			return EXIT_FAILURE;
		char cap[40];
		snprintf(cap, sizeof(cap), "O2N_UAM_MAXREG=%s", "");
		if (head[1])
			snprintf(cap, sizeof(cap), "O2N_UAM_MAXREG=%u", head[1]);
		putenv(strdup(cap));
		std::vector<unsigned char> out;
		bool ok;
		{
			DekoCompiler compiler{stages[head[0]]};
			ok = compiler.CompileGlsl(glsl.data());
			if (ok)
				compiler.MakeDksh(out);
		}
		unsigned int answer[2] = { ok ? 0u : 1u, (unsigned int)out.size() };
		fwrite(answer, 4, 2, stdout);
		fwrite(out.data(), 1, out.size(), stdout);
		fflush(stdout);
	}
	return EXIT_SUCCESS;
}

int main(int argc, char* argv[])
{
	if (argc == 2 && strcmp(argv[1], "--serve") == 0)
		return serve();
	const char *inFile = nullptr, *outFile = nullptr, *rawFile = nullptr, *tgsiFile = nullptr, *stageName = nullptr;

	static struct option long_options[] =
	{
		{ "out",     required_argument, NULL, 'o' },
		{ "raw",     required_argument, NULL, 'r' },
		{ "tgsi",    required_argument, NULL, 't' },
		{ "stage",   required_argument, NULL, 's' },
		{ "help",    no_argument,       NULL, '?' },
		{ "version", no_argument,       NULL, 'v' },
		{ "o2n-id",  no_argument,       NULL, 'I' },
		{ NULL, 0, NULL, 0 }
	};

	int opt, optidx = 0;
	while ((opt = getopt_long(argc, argv, "o:r:t:s:?v", long_options, &optidx)) != -1)
	{
		switch (opt)
		{
			case 'o': outFile = optarg; break;
			case 'r': rawFile = optarg; break;
			case 't': tgsiFile = optarg; break;
			case 's': stageName = optarg; break;
			case '?': usage(argv[0]); return EXIT_SUCCESS;
			case 'v': printf("%s - Built on %s %s\n", PACKAGE_STRING, __DATE__, __TIME__); return EXIT_SUCCESS;
			case 'I':
				if (!O2N_UAM_ID[0])
					return EXIT_FAILURE;
				printf("%s\n", O2N_UAM_ID);
				return EXIT_SUCCESS;
			default:  return usage(argv[0]);
		}
	}

	if ((argc-optind) != 1)
		return usage(argv[0]);
	inFile = argv[optind];

	if (!stageName)
	{
		fprintf(stderr, "Missing pipeline stage argument (--stage)\n");
		return EXIT_FAILURE;
	}

	if (!outFile && !rawFile && !tgsiFile)
	{
		fprintf(stderr, "No output file specified\n");
		return EXIT_FAILURE;
	}

	pipeline_stage stage;
	if (0) ((void)0);
#define TEST_STAGE(_str,_val) else if (strcmp(stageName,(_str))==0) stage = (_val)
	TEST_STAGE("vert", pipeline_stage_vertex);
	TEST_STAGE("tess_ctrl", pipeline_stage_tess_ctrl);
	TEST_STAGE("tess_eval", pipeline_stage_tess_eval);
	TEST_STAGE("geom", pipeline_stage_geometry);
	TEST_STAGE("frag", pipeline_stage_fragment);
	TEST_STAGE("comp", pipeline_stage_compute);
#undef TEST_STAGE
	else
	{
		fprintf(stderr, "Unrecognized pipeline stage: `%s'\n", stageName);
		return EXIT_FAILURE;
	}

	FILE* fin = fopen(inFile, "rb");
	if (!fin)
	{
		fprintf(stderr, "Could not open input file: %s\n", inFile);
		return EXIT_FAILURE;
	}

	fseek(fin, 0, SEEK_END);
	long fsize = ftell(fin);
	rewind(fin);

	char* glsl_source = new char[fsize+1];
	fread(glsl_source, 1, fsize, fin);
	fclose(fin);
	glsl_source[fsize] = 0;

	DekoCompiler compiler{stage};
	bool rc = compiler.CompileGlsl(glsl_source);
	delete[] glsl_source;

	if (!rc)
		return EXIT_FAILURE;

	if (outFile)
		compiler.OutputDksh(outFile);

	if (rawFile)
		compiler.OutputRawCode(rawFile);

	if (tgsiFile)
		compiler.OutputTgsi(tgsiFile);

	return EXIT_SUCCESS;
}
