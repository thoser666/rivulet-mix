#!/usr/bin/perl
#
# Checks that the OBS versions in the documentation agree with what ships.
#
# The supported OBS version is stated in three places - README.md, INSTALL.md
# and .github/release-notes-template.md - and prose does not compile: the tree
# shipped "OBS 28 or newer" in INSTALL.md next to "33+" in the README and the
# release notes, while the installer only writes OBS 33's plugin layout. Neither
# a compiler nor a test run catches that; a reader who trusts INSTALL.md
# installs the plugin where OBS 33 will not look for it.
#
# This script fails when
#   - a document names an OBS version below the oldest one the module builds and
#     runs against (30 - linux-plugin-build.yml builds and runs it with Ubuntu's
#     libobs-dev, which is OBS 30),
#   - a document pins a "tested with <version>" below the release floor (33),
#     which claims a test no release run performs, or
#   - a document never names the release floor at all, so a reader has to guess
#     which OBS the provided installer is for.
#
# Two more rules run in the default mode, because they are the same kind of
# check - a document that describes the code has to keep up with it:
#   - docs/ARCHITECTURE.md names every src/master-mix-*.c and *.h module,
#   - docs/INSTALLER-CHECK.md and installer/RivuletMixInstaller.iss agree
#     that the legacy obs-plugins4bit copy is removed.
#
# Usage: check-docs.pl [--root <dir>] [file...]
#        check-docs.pl    # defaults: README.md, INSTALL.md,
#                         #           .github/release-notes-template.md,
#                         #           plus the two rules above
#
# Exit status: 0 clean, 1 findings, 2 unreadable input - the same split
# check-locale.pl uses.
#
# Like check-locale.pl this is a text check: no OBS SDK and no build, so it runs
# next to it (.github/workflows/linux-tests.yml), in the version job of
# release.yml before anything is built, and as the "docs" step of the Docker
# image (docker/entrypoint.sh).
use strict;
use warnings;
use FindBin;
use Getopt::Long qw(GetOptions);

# The oldest OBS the module still compiles and runs against, and the version a
# release is built, installed and tested with. Keep them in step with
# linux-plugin-build.yml (30) and the release jobs (33).
my $OLDEST = 30;
my $FLOOR = 33;

my $root = "$FindBin::Bin/../..";
GetOptions('root=s' => \$root) or die "usage: $0 [--root <dir>] [file...]
";
my @files = @ARGV
    ? @ARGV
    : ("$root/README.md", "$root/INSTALL.md", "$root/.github/release-notes-template.md");

my $findings = 0;
sub finding {
	my ($where, $text) = @_;
	print "$where: $text\n";
	$findings++;
}

for my $file (@files) {
	open my $fh, '<', $file
	    or do { print STDERR "error: cannot read '$file': $!\n"; exit 2 };

	my $highest = 0;
	my $line_no = 0;
	while (my $line = <$fh>) {
		$line_no++;

		# "OBS 33", "OBS Studio 33+", "OBS 30.0.2" - a version that a reader
		# could take for a supported one.
		while ($line =~ /\bOBS(?:\s+Studio)?\s+v?(\d+)(?:\.\d+)*/g) {
			my $major = $1;
			$highest = $major if $major > $highest;
			if ($major < $OLDEST) {
				finding("$file:$line_no",
					"names OBS $major, below the oldest OBS the plugin runs on ($OLDEST)");
			}
		}

		# "tested with 32.2.1"/"getestet mit 32.2.1": a claim about a run that
		# does not happen any more, and one a reader plans an install around.
		while ($line =~ /\b(?:tested|getestet)\s+(?:with|mit)\s+v?(\d+)(?:\.\d+)*/gi) {
			if ($1 < $FLOOR) {
				finding("$file:$line_no",
					"pins 'tested with OBS $1', below the release floor ($FLOOR)");
			}
		}
	}
	close $fh;

	if ($highest < $FLOOR) {
		finding($file,
			"never names OBS $FLOOR or newer - the requirements have to say what a release needs");
	}
}

# The documents that describe the code, checked against the code. Only in the
# default run: a caller that passes files wants the version rules for those.
if (!@ARGV) {
	check_architecture($root);
	check_installer($root);
}

if ($findings) {
	print STDERR "$findings finding(s)\n";
	exit 1;
}

print "docs OK: no OBS below $OLDEST, every file names $FLOOR or newer\n";
exit 0;

sub read_text {
	my ($path) = @_;
	open my $fh, '<', $path or return undef;
	local $/;
	my $text = <$fh>;
	close $fh;
	return $text;
}

# Every module has a row in the map, so a new file cannot be added without a
# place in the picture - and a renamed one cannot leave a stale row behind.
sub check_architecture {
	my ($root) = @_;
	my $doc = "$root/docs/ARCHITECTURE.md";
	my $text = read_text($doc);
	if (!defined $text) {
		finding('docs/ARCHITECTURE.md', 'missing - the audio path has no map');
		return;
	}

	# One row per unit: the .c file, or the .h file when the module is
	# header-only (the timestamp arithmetic and the timer are). A header that
	# belongs to a .c is covered by that row.
	my %units;
	for my $file (glob("$root/src/master-mix-*.c")) {
		my $name = $file;
		$name =~ s{.*/}{};
		$units{$name} = 1;
	}
	for my $file (glob("$root/src/master-mix-*.h")) {
		my $name = $file;
		$name =~ s{.*/}{};
		(my $source = $name) =~ s{\.h$}{.c};
		$units{$name} = 1 unless -e "$root/src/$source";
	}
	my @modules = sort keys %units;
	for my $module (@modules) {
		finding('docs/ARCHITECTURE.md', "does not name $module")
		    unless index($text, $module) >= 0;
	}
}

# The checklist says the installer removes the legacy copy that OBS 33 still
# accepts. If the script stops doing it, the checklist is a lie and a user runs
# an old DLL; if the checklist stops saying it, nobody tests it.
sub check_installer {
	my ($root) = @_;
	my $doc = "$root/docs/INSTALLER-CHECK.md";
	my $iss = "$root/installer/RivuletMixInstaller.iss";
	my $legacy = 'obs-plugins\64bit';

	my $doc_text = read_text($doc);
	my $iss_text = read_text($iss);
	if (!defined $doc_text) {
		finding('docs/INSTALLER-CHECK.md', 'missing - the installer has no checklist');
		return;
	}
	if (!defined $iss_text) {
		finding('installer/RivuletMixInstaller.iss', 'missing');
		return;
	}

	finding('docs/INSTALLER-CHECK.md', "does not mention $legacy")
	    unless index($doc_text, $legacy) >= 0;
	finding('installer/RivuletMixInstaller.iss',
		"no longer removes $legacy - the checklist claims it does")
	    unless index($iss_text, $legacy) >= 0;
}
