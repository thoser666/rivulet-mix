#!/usr/bin/perl
#
# Checks that the code and the locale files agree on the MasterAudioMix.* keys.
#
# A key that exists in only one of the two places is invisible in review: the
# dock shows the raw key in one language and nothing at all in another, and
# neither warning nor compiler catches it. This script fails when
#   - the code uses a key that a locale file does not define (blank label),
#   - a locale file defines a key the code never uses (dead translation),
#   - a key is defined twice in one file (the second one silently wins), or
#   - a value that needs quoting is not quoted. OBS reads locale values with
#     its ini/text-lookup, which ends an unquoted value at the first whitespace:
#     "Master Audio Mix" comes back as "Master" (see quote-locale.pl).
#
# Usage: check-locale.pl [src-dir] [locale-dir]
#        check-locale.pl                  # defaults: src, data/locale
#
# The code side is read from the string literals in src/*.c, *.h, *.cpp and
# *.hpp, so a key that is assembled at runtime or split over two adjacent
# literals is not found here - obs_module_text("MasterAudioMix.X") with one
# literal is the form this check expects (and the form the code uses).
#
# Nothing here needs the OBS SDK: it is a text check, which is why it runs as
# its own job next to the build jobs (see .github/workflows/linux-tests.yml)
# and as a step of the release job that would otherwise ship the files.

use strict;
use warnings;

use File::Find;

my $src_dir = shift // 'src';
my $locale_dir = shift // 'data/locale';

my @errors;
sub complain {
	push @errors, join '', @_;
}

my $key_re = qr/MasterAudioMix(?:\.[A-Za-z0-9_]+)+/;

# --- what the code uses ------------------------------------------------------

die "check-locale: '$src_dir' is not a directory\n" unless -d $src_dir;

my %used; # key => "file:line" of the first use, for the error messages

find(
	{
		no_chdir => 1,
		wanted => sub {
			my $path = $File::Find::name;
			return unless -f $path;
			return unless $path =~ /\.(?:c|h|cpp|hpp)\z/;

			open my $fh, '<:raw', $path or do {
				complain("$path: $!");
				return;
			};
			local $/;
			my $text = <$fh>;
			close $fh;
			$text =~ s/\r//g;
			return if !defined $text || $text eq '';

			# Only string literals count: a key named in a comment is
			# documentation, not a label the dock can display.
			while ($text =~ /"((?:[^"\\\n]|\\.)*)"/g) {
				my $literal = $1;
				my $line = 1 + (substr($text, 0, $-[0]) =~ tr/\n//);
				while ($literal =~ /($key_re)/g) {
					my $key = $1;
					$used{$key} ||= "$path:$line";
				}
			}
		},
	},
	$src_dir,
);

complain("no MasterAudioMix.* key is used under '$src_dir'") unless %used;

# --- what the locale files define --------------------------------------------

my @locale_files = sort glob "$locale_dir/*.ini";
die "check-locale: no locale files in '$locale_dir'\n" unless @locale_files;

my %defined;    # file => { key => 1 }
my %anywhere;   # key => 1, the union over all files

for my $file (@locale_files) {
	open my $fh, '<:raw', $file or die "check-locale: $file: $!\n";
	my %seen;
	my $line_no = 0;

	while (my $line = <$fh>) {
		$line_no++;
		$line =~ s/\r?\n\z//;
		next if $line =~ /^\s*\z/;
		next if $line =~ /^\s*[;#]/;

		my $where = "$file:$line_no";
		if ($line !~ /^\s*([^=\s]+)\s*=\s*(.*)\z/) {
			complain("$where: not a key=value line");
			next;
		}
		my ($key, $value) = ($1, $2);

		if ($key !~ /^MasterAudioMix(?:\.[A-Za-z0-9_]+)+\z/) {
			complain("$where: '$key' is not a MasterAudioMix.* key");
			next;
		}
		if ($seen{$key}++) {
			complain("$where: '$key' is defined twice in this file");
			next;
		}

		$defined{$file}{$key} = 1;
		$anywhere{$key} = 1;

		# The quoting rule: every value with whitespace in it has to be
		# wrapped in exactly one pair of double quotes - OBS' lookup
		# otherwise ends the value at the first space.
		if ($value eq '') {
			complain("$where: '$key' has no value");
		} elsif ($value =~ /^"/) {
			if ($value !~ /^"[^"]+"\z/) {
				complain("$where: '$key' is not one quoted value (a quote inside the text, or an unbalanced one)");
			}
		} elsif ($value =~ /\s/) {
			complain("$where: '$key' contains whitespace but is not quoted - OBS' lookup would end it at the first space (run quote-locale.pl)");
		}
	}
	close $fh;
}

unless (-f "$locale_dir/en-US.ini") {
	complain("$locale_dir/en-US.ini is missing - it is the fallback named by OBS_MODULE_USE_DEFAULT_LOCALE");
}

# --- the two sides have to be the same set -----------------------------------

for my $key (sort keys %used) {
	for my $file (@locale_files) {
		next if $defined{$file}{$key};
		complain("$file: '$key' is missing (used at $used{$key})");
	}
}

for my $key (sort keys %anywhere) {
	next if $used{$key};
	my @files = grep { $defined{$_}{$key} } @locale_files;
	complain("'$key' is not used by the code (defined in " . join(', ', @files) . ")");
}

# --- result ------------------------------------------------------------------

if (@errors) {
	print STDERR "error: $_\n" for @errors;
	printf STDERR "error: %d problem(s) between the code and the locale files\n",
		scalar @errors;
	exit 1;
}

printf "ok: %d MasterAudioMix.* keys - all used by the code, defined in %d locale file(s), quoted where needed\n",
	scalar(keys %used), scalar(@locale_files);
exit 0;
