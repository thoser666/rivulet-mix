#!/usr/bin/perl
#
# Checks that the code and the locale files agree on the MasterAudioMix.* keys.
#
# A key that exists in only one of the two places is invisible in review: the
# dock shows the raw key in one language and nothing at all in another, and
# neither a warning nor the compiler catches it. This script fails when
#   - the code uses a key that a locale file does not define (blank label),
#   - a locale file defines a key the code never uses (dead translation),
#   - a key is defined twice in one file (the second one silently wins),
#   - a value that needs quoting is not quoted. OBS reads locale values with
#     its ini/text-lookup, which ends an unquoted value at the first whitespace:
#     "Master Audio Mix" comes back as "Master" (see quote-locale.pl), or
#   - a translation names different %1-%4 placeholders than en-US does for the
#     same key. The dock formats every status message with up to four .arg()
#     calls, so a number the translation dropped leaves an empty spot in the
#     line and one it invented stays visible as a literal "%3", or
#   - a value names a number above %4 (or %0), which no .arg() call ever fills:
#     it stays literal in every language, en-US included.
#
# Usage: check-locale.pl [src-dir] [locale-dir]
#        check-locale.pl                  # defaults: src, data/locale
#
# Exit status: 0 clean, 1 findings, 2 unusable input (no such directory, no
# locale files). The CI jobs only care about zero or not, but the two codes
# tell a broken checkout apart from a real finding.
#
# The code side is read from the string literals in src/*.c, *.h, *.cpp and
# *.hpp. Comments and character constants are skipped while scanning: a key
# that appears only in a comment is documentation, and a quote in a comment or
# in '"' must not be taken for the start of a literal. One literal per key is
# what this check expects - obs_module_text("MasterAudioMix.X"), or a helper
# that takes the same key, as the code uses it. A key assembled at runtime or
# split over two adjacent literals ("MasterAudioMix." "X") is invisible here.
#
# Nothing here needs the OBS SDK: it is a text check, which is why it runs as
# its own job next to the build jobs (see .github/workflows/linux-tests.yml),
# as a step of the release job that would otherwise ship the files, and as the
# "locale" step of the Docker image (docker/entrypoint.sh).

use strict;
use warnings;

use File::Find;

my $src_dir    = shift // 'src';
my $locale_dir = shift // 'data/locale';

sub fatal {
	print STDERR "check-locale: $_[0]\n";
	exit 2;
}

my @errors;
sub complain {
	push @errors, join '', @_;
}

# The one form a key has on both sides. Locale keys have to match it entirely,
# a literal only has to contain it - that is where the two uses differ, and
# everything else about the form stays in one place.
my $key_re = qr/MasterAudioMix(?:\.[A-Za-z0-9_]+)+/;

sub slurp {
	my $path = shift;
	open my $fh, '<:raw', $path or fatal("$path: $!");
	local $/;
	my $text = <$fh>;
	close $fh;
	return $text // '';
}

# The %1-%4 arguments a value names, as one printable list ("%1 %2", or
# "no placeholder") - the form the error messages show, and the form that is
# compared. The order is not part of it: QString::arg() fills by number, so a
# German sentence may put %2 before %1, and a number that appears twice gets the
# same argument twice - both are fine. Only which numbers appear has to match.
sub placeholders {
	my %seen;
	$seen{$1} = 1 while $_[0] =~ /%([1-4])(?!\d)/g;
	return 'no placeholder' unless %seen;
	return join ' ', map {"%$_"} sort { $a <=> $b } keys %seen;
}

# Numbers that no argument ever fills. The dock passes at most four
# (values[0..3]), so %5 and above - and %0 - stay literal in the status line, in
# every language. This is a property of the line itself, not of a translation,
# so it is checked in every file, en-US included.
sub unfilled_placeholders {
	my %seen;
	$seen{$1} = 1 while $_[0] =~ /%(\d+)/g;
	return map {"%$_"} grep { $_ < 1 || $_ > 4 } sort { $a <=> $b } keys %seen;
}

# --- what the code uses ------------------------------------------------------
#
# One pass over the file, with comments, character constants and string
# literals consumed as they appear. Order matters: whatever is matched first is
# stepped over, so a ' in a comment cannot open a character constant and a '"'
# in code cannot open a literal that runs over the real key behind it.

my $token = qr{
	//[^\n]*                  # line comment
	| /\* .*? \*/             # block comment
	| '(?:\\.|[^'\\\n])*'     # character constant
	| "(?<literal>(?:\\.|[^"\\\n])*)"
}sx;

fatal("'$src_dir' is not a directory") unless -d $src_dir;

my @sources;
find(
	{
		no_chdir => 1,
		wanted   => sub {
			my $path = $File::Find::name;
			push @sources, $path
				if -f $path && $path =~ /\.(?:c|h|cpp|hpp)\z/;
		},
	},
	$src_dir,
);
@sources = sort @sources;    # stable error messages, whatever the file system says

my %used;    # key => 'file:line' of the first use

for my $path (@sources) {
	my $text = slurp($path);
	my $line = 1;    # line the previous token started on
	my $last = 0;    # offset of the previous token

	while ($text =~ /$token/g) {
		$line += (substr($text, $last, $-[0] - $last) =~ tr/\n//);
		$last = $-[0];
		next unless defined $+{literal};    # a comment or a character constant

		my $literal = $+{literal};
		while ($literal =~ /($key_re)/g) {
			$used{$1} //=
				sprintf '%s:%d', $path,
				$line + (substr($literal, 0, $-[0]) =~ tr/\n//);
		}
	}
}

complain("no MasterAudioMix.* key is used under '$src_dir'") unless %used;

# --- what the locale files define --------------------------------------------

fatal("'$locale_dir' is not a directory") unless -d $locale_dir;

my @locale_files = sort glob "$locale_dir/*.ini";
fatal("no locale files in '$locale_dir'") unless @locale_files;

my $key_only = qr/\A(?:$key_re)\z/;

my %values;      # file => { key => the value as written }
my %args;        # file => { key => its placeholders, canonical }
my %anywhere;    # key => 1, the union over all files

for my $file (@locale_files) {
	my $text = slurp($file);

	# A BOM in front of the first key makes it unreadable here, and OBS' ini
	# parser has no use for one either - say so instead of "not a key".
	if ($text =~ s/\A\xEF\xBB\xBF//) {
		complain("$file: starts with a UTF-8 BOM - save it without one");
	}

	# CRLF is what the checkout has on Windows; the line ending is not what
	# this checks, and stripping it here keeps the value rules below honest.
	$text =~ s/\r//g;

	my %seen;
	my $line_no = 0;

	for my $line (split /\n/, $text, -1) {
		$line_no++;
		next if $line =~ /\A\s*\z/;
		next if $line =~ /\A\s*[;#]/;

		my $where = "$file:$line_no";
		if ($line !~ /\A\s*([^=\s]+)\s*=\s*(.*)\z/) {
			complain("$where: not a key=value line");
			next;
		}
		my ($key, $value) = ($1, $2);

		if ($key !~ $key_only) {
			complain("$where: '$key' is not a MasterAudioMix.* key");
			next;
		}
		if ($seen{$key}++) {
			complain("$where: '$key' is defined twice in this file");
			next;
		}

		$values{$file}{$key} = $value;
		$args{$file}{$key}   = placeholders($value);
		$anywhere{$key} = 1;

		# The quoting rule: OBS' lookup ends an unquoted value at the first
		# whitespace, so every value with whitespace in it has to be one
		# quoted run - the same values quote-locale.pl wraps.
		my ($inner) = $value =~ /\A"([^"]*)"\z/;
		if ($value eq '') {
			complain("$where: '$key' has no value");
		} elsif (defined $inner) {
			if ($inner eq '') {
				complain("$where: '$key' is quoted but empty - OBS would show a blank label");
			}
		} elsif ($value =~ /\A"/) {
			complain("$where: '$key' is not one quoted value (unbalanced, or a quote inside the text)");
		} elsif ($value =~ /\s/) {
			complain("$where: '$key' contains whitespace but is not quoted - OBS' lookup would end it at the first space (run quote-locale.pl)");
		}

		my @unfilled = unfilled_placeholders($value);
		complain("$where: '$key' uses " . join(', ', @unfilled) . " - the dock passes four arguments (%1-%4), so it stays literal")
			if @unfilled;
	}
}

# en-US is the reference the other files are compared with, so it is looked for
# once and the result is reused below.
my $reference = "$locale_dir/en-US.ini";
my $have_reference = -f $reference;
unless ($have_reference) {
	complain("$reference is missing - it is the fallback named by OBS_MODULE_USE_DEFAULT_LOCALE");
}

# --- the two sides have to be the same set -----------------------------------

for my $key (sort keys %used) {
	for my $file (@locale_files) {
		next if exists $values{$file}{$key};
		complain("$file: '$key' is missing (used at $used{$key})");
	}
}

for my $key (sort keys %anywhere) {
	next if $used{$key};
	my @files = grep { exists $values{$_}{$key} } @locale_files;
	complain("'$key' is not used by the code (defined in " . join(', ', @files) . ')');
}

# --- and every translation has to name the same arguments --------------------
#
# Per key and against en-US, not across the whole file: a value that lost an
# argument is still a full sentence, and the mistake is in the one line. A key
# that only one side defines is already reported above, so it is skipped here.

if ($have_reference) {
	for my $key (sort keys %{ $values{$reference} }) {
		my $want = $args{$reference}{$key};
		for my $file (@locale_files) {
			next if $file eq $reference;
			next unless exists $values{$file}{$key};
			my $have = $args{$file}{$key};
			next if $have eq $want;
			complain(sprintf "%s: '%s' uses %s, en-US uses %s - the line would drop an argument or show one too many",
				$file, $key, $have, $want);
		}
	}
}

# --- result ------------------------------------------------------------------

if (@errors) {
	print STDERR "error: $_\n" for @errors;
	printf STDERR "error: %d problem(s) between the code and the locale files\n",
		scalar @errors;
	exit 1;
}

printf "ok: %d MasterAudioMix.* keys - all used by the code, defined in %d locale file(s), quoted where needed, same %%1-%%4 as en-US\n",
	scalar(keys %used), scalar(@locale_files);
exit 0;
