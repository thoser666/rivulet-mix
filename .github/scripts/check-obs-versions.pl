#!/usr/bin/perl
#
# Checks that the pinned OBS versions agree in all three places that name them.
#
# A release build needs two numbers to match: the SDK it downloads and the
# SHA-256 the download is checked against. The versions live in the workflows,
# the hashes in the PowerShell script, and the script also has its own copy of
# the versions for the "another version must bring its own hash" guard. A bump
# that touches two of the three places compiles fine on develop and fails at
# the tag, or worse, at the next release.
#
#   perl .github/scripts/check-obs-versions.pl
#   perl .github/scripts/check-obs-versions.pl --root <dir>   (for the test)
#
# Exit 1 on a mismatch, on a missing value, or on a file that stopped naming
# one of them. Test: test-check-obs-versions.sh

use strict;
use warnings;
use Getopt::Long qw(GetOptions);

my $root = '.';
GetOptions('root=s' => \$root) or die "usage: $0 [--root <dir>]\n";

my @sources = (
    {
        file  => '.github/workflows/msvc-build.yml',
        label => 'msvc-build.yml',
        keys  => {
            obs  => qr/(?m)^\s*OBS_STUDIO_VERSION:\s*'([^']+)'/,
            deps => qr/(?m)^\s*OBS_DEPS_VERSION:\s*'([^']+)'/,
        },
    },
    {
        file  => '.github/workflows/release.yml',
        label => 'release.yml',
        keys  => {
            obs  => qr/(?m)^\s*OBS_STUDIO_VERSION:\s*'([^']+)'/,
            deps => qr/(?m)^\s*OBS_DEPS_VERSION:\s*'([^']+)'/,
        },
    },
    {
        file  => '.github/scripts/build-windows-msvc.ps1',
        label => 'build-windows-msvc.ps1 ($Pinned*)',
        keys  => {
            obs  => qr/(?m)^\$PinnedObsStudioVersion\s*=\s*'([^']+)'/,
            deps => qr/(?m)^\$PinnedObsDepsVersion\s*=\s*'([^']+)'/,
        },
    },
    {
        # The parameters' defaults are what a local run uses; they have to be
        # the pinned versions too, or a developer builds against something else
        # than CI without noticing.
        file  => '.github/scripts/build-windows-msvc.ps1',
        label => 'build-windows-msvc.ps1 (param defaults)',
        keys  => {
            obs  => qr/(?m)^\s*\[string\] \$ObsStudioVersion\s*=\s*'([^']+)'/,
            deps => qr/(?m)^\s*\[string\] \$ObsDepsVersion\s*=\s*'([^']+)'/,
        },
    },
);

my @errors;
my %seen;    # key -> [[label, value], ...]

for my $source (@sources) {
    my $path = "$root/$source->{file}";
    my $text = read_file($path);
    if (!defined $text) {
        push @errors, "$source->{file} is missing or unreadable";
        next;
    }

    for my $key (sort keys %{ $source->{keys} }) {
        my ($value) = $text =~ $source->{keys}{$key};
        if (!defined $value) {
            push @errors,
                "$source->{label} no longer names the $key version"
                . ' - the check has to be updated with it';
            next;
        }
        push @{ $seen{$key} }, [ $source->{label}, $value ];
    }
}

for my $key (sort keys %seen) {
    my @entries = @{ $seen{$key} };
    my %values = map { $_->[1] => 1 } @entries;
    next if keys %values == 1;

    my $what = $key eq 'obs' ? 'OBS Studio' : 'obs-deps';
    push @errors, "the $what version differs:";
    push @errors, map { sprintf "  %-42s %s", $_->[0], $_->[1] } @entries;
}

if (@errors) {
    print "::error::the pinned OBS versions disagree\n";
    print "  $_\n" for @errors;
    print "Bump all of them together: the two workflows, \$Pinned* and the\n";
    print "parameter defaults in build-windows-msvc.ps1, and the three SHA-256\n";
    print "hashes next to them.\n";
    exit 1;
}

my $obs  = $seen{obs}[0][1];
my $deps = $seen{deps}[0][1];
printf "obs versions OK: %s / %s in %d places\n",
    $obs, $deps, scalar(@{ $seen{obs} }) + scalar(@{ $seen{deps} });
exit 0;

sub read_file {
    my ($path) = @_;
    open my $fh, '<', $path or return undef;
    local $/;
    my $text = <$fh>;
    close $fh;
    return $text;
}
