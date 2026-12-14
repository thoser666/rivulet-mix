#!/usr/bin/perl
#
# Checks that the Linux build has exactly one pinned Docker base, and that the
# checks and the release build use it.
#
# The release job does not build a container of its own: it calls
# docker/run.sh, which builds the image from docker/Dockerfile. That is the
# whole reason a green release and a green local run mean the same thing - one
# Dockerfile, one digest, one Arch Linux Archive snapshot.
#
# Nothing enforces that by accident. A workflow that pulls `archlinux:latest`
# for a container step, a second Dockerfile next to the first, a digest copied
# into a document and then bumped in one place only, or a `docker build` in a
# workflow that bypasses docker/run.sh - each of them makes the release build
# something other than what was tested, and none of them fails to compile.
#
# This script fails when
#   - docker/Dockerfile is missing, has no single FROM, or does not pin its
#     base as <image>:<dated tag> at a sha256 digest,
#   - the ARCH_SNAPSHOT argument is missing or names a different day than the
#     base image tag (the two pins have to be the same day),
#   - another Dockerfile exists anywhere in the tree,
#   - a document, workflow or script names another base image reference - a
#     different tag, a different digest, or the moving `latest` tag,
#   - a document, workflow or script builds an image from another Dockerfile,
#     pulls one, or runs a container that docker/run.sh did not build.
#
# Usage: check-docker-pin.pl [--root <dir>]
#
# Exit status: 0 clean, 1 findings, 2 unreadable input - the same split
# check-locale.pl and check-docs.pl use.
#
# Test: test-check-docker-pin.sh
use strict;
use warnings;
use FindBin;
use Getopt::Long qw(GetOptions);
use File::Find ();

my $root = "$FindBin::Bin/../..";
GetOptions('root=s' => \$root) or die "usage: $0 [--root <dir>]\n";

my $dockerfile = 'docker/Dockerfile';
my $runner     = 'docker/run.sh';

my $findings = 0;
sub finding {
	my ($where, $text) = @_;
	print "$where: $text\n";
	$findings++;
}

sub read_text {
	my ($path) = @_;
	open my $fh, '<', $path or return undef;
	local $/;
	my $text = <$fh>;
	close $fh;
	return $text;
}

my $text = read_text("$root/$dockerfile");
if (!defined $text) {
	print STDERR "error: cannot read '$dockerfile': $!\n";
	exit 2;
}
my @lines = split /\n/, $text;

# --- the base image and its two pins ---------------------------------------
my @from;
for my $i (0 .. $#lines) {
	push @from, [ $i + 1, $1 ] if $lines[$i] =~ /^\s*FROM\s+(.+?)\s*$/i;
}
if (@from != 1) {
	finding($dockerfile,
		scalar(@from) . ' FROM lines; the image needs exactly one base');
	exit_with_findings();
}

my ($from_line, $base) = @{ $from[0] };
$base =~ s/^--platform=\S+\s+//;

my $hex = '[0-9a-f]{64}';
my ($image, $tag, $digest) =
	$base =~ m{\A([A-Za-z0-9._/-]+):([^@\s]+)\@sha256:($hex)\z};

if (!defined $image) {
	if ($base !~ /\@sha256:$hex/) {
		finding("$dockerfile:$from_line",
			'the base image has no sha256 digest - a tag alone moves');
	} elsif ($base !~ /:[^@\s]+\@sha256:/) {
		finding("$dockerfile:$from_line",
			'the base image has no tag next to its digest - the snapshot date is unknown');
	} else {
		finding("$dockerfile:$from_line",
			"cannot read the base image '$base' (expected <image>:<tag> at a sha256 digest)");
	}
	exit_with_findings();
}

my $tag_date;
if ($tag =~ /\Abase-(\d{4})(\d{2})(\d{2})(?:\.\d+)*\z/) {
	$tag_date = "$1/$2/$3";
} else {
	finding("$dockerfile:$from_line",
		"the tag '$tag' is not a dated base tag (base-YYYYMMDD.N.NNNNNN), so the package snapshot cannot be checked");
}

# One ARCH_SNAPSHOT, and the same day as the image. Two different days mix an
# old base with newer packages and are exactly the drift this check is for.
my @snapshots;
for my $i (0 .. $#lines) {
	next unless $lines[$i] =~ /^\s*ARG\s+ARCH_SNAPSHOT=(\S+)/;
	push @snapshots, [ $i + 1, $1 ];
}
if (@snapshots != 1) {
	finding($dockerfile,
		scalar(@snapshots) . ' ARCH_SNAPSHOT arguments; the packages need exactly one snapshot');
} elsif ($snapshots[0][1] !~ m{\A\d{4}/\d{2}/\d{2}\z}) {
	finding("$dockerfile:$snapshots[0][0]",
		"ARCH_SNAPSHOT is '$snapshots[0][1]', expected YYYY/MM/DD");
} elsif (defined $tag_date && $snapshots[0][1] ne $tag_date) {
	finding("$dockerfile:$snapshots[0][0]",
		"ARCH_SNAPSHOT is $snapshots[0][1] but the base image is from $tag_date - move both pins together");
}

# --- every other place that could name or build a base ---------------------
my @files;
File::Find::find(
	{
		no_chdir => 1,
		wanted   => sub {
			my $rel = $File::Find::name;
			$rel =~ s{\A\Q$root\E/?}{};
			return if $rel =~ m{\A(?:\.git|build|dist|node_modules|\.ci-deps)/};
			return unless $rel =~ /\.(?:md|ya?ml|sh|ps1|pl)\z/;
			# This script and its fixtures name the tags on purpose.
			return if $rel eq '.github/scripts/check-docker-pin.pl';
			return if $rel eq '.github/scripts/test-check-docker-pin.sh';
			push @files, $rel;
		},
	},
	$root
);

my %referenced;    # file -> names the base image somewhere

for my $rel (sort @files) {
	my $body = read_text("$root/$rel");
	next if !defined $body;

	my $line_no = 0;
	for my $line (split /\n/, $body) {
		$line_no++;

		# A reference to the Arch base: a dated tag, the moving latest, or a
		# bare digest. Anything else (a sed pattern, a prose word) is not a
		# reference and is left alone.
		while ($line =~ m{(archlinux:[^\s`'"()\[\]\\]+|archlinux\@sha256:$hex)}g) {
			my $ref = $1;
			my ($name, $ref_digest) = split /\@sha256:/, $ref;

			if (!defined $ref_digest) {
				my ($ref_tag) = $name =~ /\Aarchlinux:(.+)\z/;
				next if !defined $ref_tag;
				if ($ref_tag eq 'latest') {
					finding("$rel:$line_no",
						"names the moving tag archlinux:latest; the pin is archlinux:$tag");
					next;
				}
				next unless $ref_tag =~ /\A(?:base-)?\d{8}(?:\.\d+)+\z/;
				if ($ref_tag ne $tag) {
					finding("$rel:$line_no",
						"names archlinux:$ref_tag, the Dockerfile pins archlinux:$tag");
				}
				next;
			}

			if ($ref_digest ne $digest) {
				finding("$rel:$line_no",
					"names the digest $ref_digest, the Dockerfile pins $digest");
			}
			if (defined $name && $name =~ /\Aarchlinux:(.+)\z/ && $1 ne $tag) {
				finding("$rel:$line_no",
					"names archlinux:$1, the Dockerfile pins archlinux:$tag");
			}
		}

		# A second way to build or run the image. docker/run.sh is the one that
		# exists so the checks and the release cannot build different things: it
		# builds the pinned Dockerfile and checks the two pins first. A document
		# may spell out the two commands it is hiding (with -f $dockerfile and
		# the image name it produces); anything else is a second path.
		next if $rel eq $runner;
		# YAML puts the command behind `- run: `, a script behind nothing.
		next
			unless $line =~
			/^\s*(?:-\s+|[\w.-]+:\s+)*(?:(?:\w+=\S+)\s+)*docker\s+(build|run|create|pull)\b/;
		my $verb = $1;
		if ($verb eq 'build') {
			if ($line !~ m{-f\s+\S*\Q$dockerfile\E(?![\w.-])}) {
				finding("$rel:$line_no",
					"builds an image without -f $dockerfile");
			}
		} elsif ($verb eq 'pull') {
			finding("$rel:$line_no",
				"pulls an image itself; $runner builds the one pinned base");
		} elsif ($line !~ /\brivulet-mix-linux\b|\$\{?IMAGE\b/) {
			finding("$rel:$line_no",
				"runs a container that $runner did not build");
		}
	}

	$referenced{$rel} = 1 if $body =~ /archlinux:/;
}

# --- a second Dockerfile ---------------------------------------------------
my @dockerfiles;
File::Find::find(
	{
		no_chdir => 1,
		wanted   => sub {
			my $rel = $File::Find::name;
			$rel =~ s{\A\Q$root\E/?}{};
			return if $rel =~ m{\A(?:\.git|build|dist|node_modules|\.ci-deps)/};
			return
				unless $rel =~
				m{(?:\A|/)(?:Dockerfile(?:\.[\w.-]+)?|[\w.-]+\.Dockerfile)\z};
			push @dockerfiles, $rel;
		},
	},
	$root
);
for my $rel (sort @dockerfiles) {
	next if $rel eq $dockerfile;
	finding($rel,
		"a second Dockerfile; every Linux build has to use $dockerfile");
}

exit_with_findings();

sub exit_with_findings {
	if ($findings) {
		print "\n$findings finding(s): one pinned Docker base is what makes a green\n";
		print "release and a green local run the same build. Keep the tag, the digest\n";
		print "and ARCH_SNAPSHOT in $dockerfile, and build through $runner.\n";
		exit 1;
	}
	printf "docker pin OK: %s:%s at sha256:%s... from snapshot %s, %d reference(s)\n",
		$image, $tag, substr($digest, 0, 12), $snapshots[0][1],
		scalar(keys %referenced);
	exit 0;
}
