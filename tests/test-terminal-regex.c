#include <glib.h>
#include <string.h>

#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

#include "terminal/terminal-regex.h"

static pcre2_code *
compile_pattern (const gchar *pattern)
{
  gint error_number;
  PCRE2_SIZE error_offset;
  pcre2_code *code;

  code = pcre2_compile_8 ((PCRE2_SPTR8) pattern,
                          PCRE2_ZERO_TERMINATED,
                          PCRE2_UTF | PCRE2_UCP | PCRE2_MULTILINE,
                          &error_number,
                          &error_offset,
                          NULL);
  g_assert_nonnull (code);
  return code;
}

static gint
match (pcre2_code *code,
       const gchar *text,
       PCRE2_SIZE *start,
       PCRE2_SIZE *end)
{
  pcre2_match_data *match_data;
  gint result;
  PCRE2_SIZE *ovector;

  match_data = pcre2_match_data_create_from_pattern_8 (code, NULL);
  result = pcre2_match_8 (code,
                          (PCRE2_SPTR8) text,
                          strlen (text),
                          0,
                          0,
                          match_data,
                          NULL);
  if (result >= 0)
    {
      ovector = pcre2_get_ovector_pointer_8 (match_data);
      if (start != NULL)
        *start = ovector[0];
      if (end != NULL)
        *end = ovector[1];
    }
  pcre2_match_data_free_8 (match_data);
  return result;
}

static void
test_url_wrapping (void)
{
  pcre2_code *code = compile_pattern (REGEX_URL_AS_IS);
  const gchar *text = "https://one.example/x\nhttps://two.example/y";
  const gchar *ordinary_text = "https://one.example/x\nordinary next line";
  PCRE2_SIZE start;
  PCRE2_SIZE end;
  PCRE2_SIZE ordinary_start;
  PCRE2_SIZE ordinary_end;

  g_assert_cmpint (match (code, text, &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, 0);
  g_assert_cmpuint (end, ==, strlen ("https://one.example/x"));
  g_assert_cmpint (match (code, ordinary_text, &ordinary_start, &ordinary_end), >=, 0);
  g_assert_cmpuint (ordinary_start, ==, 0);
  g_assert_cmpuint (ordinary_end, ==, strlen ("https://one.example/x"));
  pcre2_code_free (code);
}

static void
test_listing_boundaries (void)
{
  const gchar *paths[] = { ".debug/", "models/", "./.debug/", "/tmp/.debug/", "~/artifacts/", "artifacts/anatomy-" };
  const gchar *rows[] = {
    "drwxr-xr-x", "-rw-r--r--", "lrwxrwxrwx", "crw-rw----", "brw-rw----",
    "prw-------", "srwxrwxrwx", "drwxr-xr-x+", "drwxr-xr-x.", "drwxr-xr-x@",
    "-rwsr-Sr-T", "-rwxrwxrwt",
    "338.7M \u2502   \u251c\u2500\u2500 uv-build*", "4.0K fixtures/", "132B report.txt",
    "1.2GiB archive/", "\u250c\u2500\u2500 first/", "\u2514\u2500\u2500 last/",
    "30 Dec 02:38 \u251c\u2500\u2500 source.txt", "0d 5f \u251c\u2500\u2500 prompts/",
  };
  const gchar *breaks[] = { "\n", "\r\n", "\n    ", "\r\n\t", " \n    " };
  const gchar *patterns[] = { REGEX_FILE_PATH, REGEX_URL_FILE, REGEX_URL_AS_IS };
  const gchar *prefixes[] = { "", "file:///tmp/", "https://example.com/" };

  for (guint pattern = 0; pattern < G_N_ELEMENTS (patterns); pattern++)
    {
      pcre2_code *code = compile_pattern (patterns[pattern]);
      for (guint path = 0; path < G_N_ELEMENTS (paths); path++)
        for (guint row = 0; row < G_N_ELEMENTS (rows); row++)
          for (guint line_break = 0; line_break < G_N_ELEMENTS (breaks); line_break++)
            for (guint metadata = 0; metadata < 2; metadata++)
              {
                gchar *text = g_strconcat (prefixes[pattern], paths[path], breaks[line_break], rows[row],
                                           metadata ? " 2 lewis 6.1G 8 Sep 01:27 .config/" : "", NULL);
                PCRE2_SIZE start, end;
                gint result = match (code, text, &start, &end);

                if (result < 0 || start != 0 || end != strlen (prefixes[pattern]) + strlen (paths[path]))
                  g_test_message ("listing boundary: %s", text);
                g_assert_cmpint (result, >=, 0);
                g_assert_cmpuint (start, ==, 0);
                g_assert_cmpuint (end, ==, strlen (prefixes[pattern]) + strlen (paths[path]));
                g_free (text);
              }
      pcre2_code_free (code);
    }
}

static void
test_permission_like_path_components (void)
{
  pcre2_code *code = compile_pattern (REGEX_FILE_PATH);
  const gchar *cases[] = {
    ".debug/", "models/", "exports/reports/",
    "artifacts/\n    drwxr-xr-x-notes.txt",
    "artifacts/\r\ndrwxr-xr-x.json",
    "artifacts/anatomy-\n  drwxr-xr-x-notes/report.json",
    "artifacts/\n    338.7M-notes.txt", "models/\n4.0K/weights.bin", "data/\n132B.txt",
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      PCRE2_SIZE start, end;
      g_assert_cmpint (match (code, cases[i], &start, &end), >=, 0);
      g_assert_cmpuint (start, ==, 0);
      g_assert_cmpuint (end, ==, strlen (cases[i]));
    }
  pcre2_code_free (code);
}

static void
test_file_path_fragments (void)
{
  pcre2_code *code = compile_pattern (REGEX_FILE_PATH);
  const gchar *cases[] = {
    "exports/VOLUME.html#combination_922",
    "(exports/VOLUME.html#combination_922)",
    "Read(~/tasks/diet/exports/VOLUME.html#combination_922)",
    "./VOLUME.html#combination_922",
    "VOLUME.html#combination_922",
    "(exports/VOLUME.html#section%20one)",
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      PCRE2_SIZE start, end;
      const gchar *path = strchr (cases[i], '(');
      gsize offset = path != NULL ? path + 1 - cases[i] : 0;
      gsize length = strlen (cases[i]);
      if (cases[i][length - 1] == ')')
        length--;
      g_assert_cmpint (match (code, cases[i], &start, &end), >=, 0);
      g_assert_cmpuint (start, ==, offset);
      g_assert_cmpuint (end, ==, length);
    }
  g_assert_cmpint (match (code, "57216.795612#section", NULL, NULL), ==, PCRE2_ERROR_NOMATCH);
  pcre2_code_free (code);
}

static void
test_file_path_hyphen_wrapping (void)
{
  pcre2_code *code = compile_pattern (REGEX_FILE_PATH);
  const struct { const gchar *text; const gchar *prefix; gsize suffix; } cases[] = {
    { "Audit results (artifacts/anatomy-\n  tree-toggle-audit/verification-summary.json).", "Audit results (", 2 },
    { "Read(~/artifacts/anatomy-\r\n    tree-toggle-audit/verification-summary.json)", "Read(", 1 },
    { "/tmp/artifacts/anatomy-\ntree-toggle-audit/verification-summary.json", "", 0 },
  };
  PCRE2_SIZE start, end;

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_assert_cmpint (match (code, cases[i].text, &start, &end), >=, 0);
      g_assert_cmpuint (start, ==, strlen (cases[i].prefix));
      g_assert_cmpuint (end, ==, strlen (cases[i].text) - cases[i].suffix);
    }

  /* Hyphenated prose and blank paragraphs must not become one path. */
  g_assert_cmpint (match (code, "message-\n  next.json", &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, strlen ("message-\n  "));
  g_assert_cmpint (match (code, "artifacts/anatomy-\n\n  tree-toggle-audit/summary.json", &start, &end), >=, 0);
  g_assert_cmpuint (end, ==, strlen ("artifacts/anatomy-"));
  pcre2_code_free (code);
}

static void
test_file_path_parenthesized_spaces (void)
{
  pcre2_code *code = compile_pattern (REGEX_FILE_PATH);
  const gchar *cases[] = {
    "/home/lewis/Desktop/\nMusic/Album Covers",
    "/\r\n  home/lewis/Desktop/Music/Album Covers/Cover sources.tsv",
    "~/Desktop/Music/Album Covers",
    "./Music/Album  Covers/",
    "../Music/Album Covers/Cover sources.tsv#notes",
  };
  PCRE2_SIZE start, end;

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      gchar *text = g_strdup_printf ("Saved (%s), then stopped.", cases[i]);
      g_assert_cmpint (match (code, text, &start, &end), >=, 0);
      g_assert_cmpuint (start, ==, strlen ("Saved ("));
      g_assert_cmpuint (end - start, ==, strlen (cases[i]));
      g_free (text);
    }

  g_assert_cmpint (match (code, "/home/lewis/Dev/fuzzy-rank diff --stat -- src/token_match.rs", &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, 0);
  g_assert_cmpuint (end, ==, strlen ("/home/lewis/Dev/fuzzy-rank"));
  pcre2_code_free (code);
}

static void
test_file_path_line_references (void)
{
  pcre2_code *code = compile_pattern (REGEX_FILE_PATH);
  const gchar *cases[] = {
    "/home/lewis/Dev/pi-session-search/docs/SESSION_SEARCH.md:46",
    "/home/lewis/Dev/aibackman/README.md:248",
    "docs/ARCHIVE_SEARCH.md:673",
    "./src/lib.rs:46:2",
    "/home/lewis/Dev/tgbackman/crates/telegram-archive-reader/src/ \n    lib.rs",
    "./src/ \t\r\n    lib.rs:46",
  };
  PCRE2_SIZE start, end;

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      gchar *text = g_strdup_printf ("See (%s).", cases[i]);
      g_assert_cmpint (match (code, text, &start, &end), >=, 0);
      g_assert_cmpuint (start, ==, strlen ("See ("));
      g_assert_cmpuint (end - start, ==, strlen (cases[i]));
      g_free (text);
    }

  g_assert_cmpint (match (code, "src/lib.rs:460x", &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, 0);
  g_assert_cmpuint (end, ==, strlen ("src/lib.rs"));
  pcre2_code_free (code);
}

static void
test_file_path_boundaries (void)
{
  pcre2_code *code = compile_pattern (REGEX_FILE_PATH);
  const gchar *wrapped_absolute = "/\nhome/lewis/.local/share/pcmanfm/ui/pref.ui";
  const gchar *wrapped_relative = "src/\npref.c";
  const gchar *wrapped_crlf = "/\r\nhome/lewis/pref.ui";
  const gchar *wrapped_indented = "Read(~/\n    Dev/fsx/README.md)";
  const gchar *mid_component_break = "/home/lew\nis/pref.ui";
  const gchar *incomplete_closing_bracket = "ad6258e7-c84b-470d-93ff-58ec1b3f89cd/task-390)";
  const gchar *wrapped_tool_path = "Read(~/Dev/fsx/README.md)";
  const gchar *wrapped_tool_parentheses = "Read(~/Dev/fsx/file(name).md)";
  const gchar *parenthesized_relative = "(exports/EXACT_ITEM_COUNT.html)";
  const gchar *parenthesized_absolute = "(/home/lewis/tasks/diet/exports/EXACT_ITEM_COUNT.html)";
  const gchar *unclosed_function_expression = "fs.readFileSync(paths.events";
  const gchar *wrapped_tree_path = "324ed101a15ad00132e9664f04bdeb82b08a203e3f6b3c1207d2e688c3c5ec84  experiments/bole-tree-verify/hip/\n    iq4_nl_q16_attention.hip";
  const gchar *scoped_package_path = "~/.local/share/qwen-r9700/pi/0.84.2/node_modules/@earendil-works/pi-c";
  PCRE2_SIZE start;
  PCRE2_SIZE end;

  g_assert_cmpint (match (code, "résumé.cpp --line 20", &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, 0);
  g_assert_cmpuint (end, ==, strlen ("résumé.cpp"));
  g_assert_cmpint (match (code, ".gitignore", NULL, NULL), >=, 0);
  g_assert_cmpint (match (code, ".123", NULL, NULL), ==, PCRE2_ERROR_NOMATCH);
  g_assert_cmpint (match (code, "Makefile", NULL, NULL), >=, 0);
  g_assert_cmpint (match (code, "tests.output_contract.CopyPreviewContractTests.test_non_utf8", NULL, NULL), >=, 0);
  g_assert_cmpint (match (code, "57216.795612", NULL, NULL), ==, PCRE2_ERROR_NOMATCH);
  g_assert_cmpint (match (code, " 338.7M \u251c\u2500\u2500 uv-build*", NULL, NULL), ==, PCRE2_ERROR_NOMATCH);
  g_assert_cmpint (match (code, " 4.0K report.txt", &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, strlen (" 4.0K "));
  g_assert_cmpuint (end, ==, strlen (" 4.0K report.txt"));
  g_assert_cmpint (match (code, wrapped_absolute, &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, 0);
  g_assert_cmpuint (end, ==, strlen (wrapped_absolute));
  g_assert_cmpint (match (code, wrapped_relative, &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, 0);
  g_assert_cmpuint (end, ==, strlen (wrapped_relative));
  g_assert_cmpint (match (code, wrapped_crlf, &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, 0);
  g_assert_cmpuint (end, ==, strlen (wrapped_crlf));
  g_assert_cmpint (match (code, wrapped_indented, &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, strlen ("Read("));
  g_assert_cmpuint (end, ==, strlen (wrapped_indented) - 1);
  g_assert_cmpint (match (code, mid_component_break, &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, 0);
  g_assert_cmpuint (end, ==, strlen ("/home/lew"));
  g_assert_cmpint (match (code, wrapped_tool_path, &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, strlen ("Read("));
  g_assert_cmpuint (end, ==, strlen (wrapped_tool_path) - 1);
  g_assert_cmpint (match (code, wrapped_tool_parentheses, &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, strlen ("Read("));
  g_assert_cmpuint (end, ==, strlen (wrapped_tool_parentheses) - 1);
  g_assert_cmpint (match (code, parenthesized_relative, &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, 1);
  g_assert_cmpuint (end, ==, strlen (parenthesized_relative) - 1);
  g_assert_cmpint (match (code, parenthesized_absolute, &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, 1);
  g_assert_cmpuint (end, ==, strlen (parenthesized_absolute) - 1);
  g_assert_cmpint (match (code, incomplete_closing_bracket, &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, 0);
  g_assert_cmpuint (end, ==, strlen (incomplete_closing_bracket) - 1);
  g_assert_cmpint (match (code, unclosed_function_expression, NULL, NULL), ==, PCRE2_ERROR_NOMATCH);
  g_assert_cmpint (match (code, wrapped_tree_path, &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, strlen ("324ed101a15ad00132e9664f04bdeb82b08a203e3f6b3c1207d2e688c3c5ec84  "));
  g_assert_cmpuint (end, ==, strlen (wrapped_tree_path));
  g_assert_cmpint (match (code, scoped_package_path, &start, &end), >=, 0);
  g_assert_cmpuint (start, ==, 0);
  g_assert_cmpuint (end, ==, strlen (scoped_package_path));
  pcre2_code_free (code);
}

int
main (int argc,
      char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/regex/url/wrapped-boundary", test_url_wrapping);
  g_test_add_func ("/regex/path/boundaries", test_file_path_boundaries);
  g_test_add_func ("/regex/path/hyphen-wrapping", test_file_path_hyphen_wrapping);
  g_test_add_func ("/regex/path/parenthesized-spaces", test_file_path_parenthesized_spaces);
  g_test_add_func ("/regex/path/line-references", test_file_path_line_references);
  g_test_add_func ("/regex/path/listing-boundaries", test_listing_boundaries);
  g_test_add_func ("/regex/path/permission-like-components", test_permission_like_path_components);
  g_test_add_func ("/regex/path/fragments", test_file_path_fragments);
  return g_test_run ();
}
