#!/usr/bin/perl
#
# Checks the GitHub issue forms in .github/ISSUE_TEMPLATE/.
#
# A form is YAML that GitHub parses on its own: a missing `name`, a field
# without a `label` or a duplicated `id` does not fail a build, it fails when a
# user opens the form - and then the form is simply not offered. The bug form
# also has to keep its pointer to SECURITY.md: a memory-safety report that
# starts as a public issue cannot be taken back.
#
#   perl .github/scripts/check-issue-forms.pl
#   perl .github/scripts/check-issue-forms.pl --root <dir>   (for the test)
#
# Exit 1 on a finding, 2 when there is nothing to check. Test:
# test-check-issue-forms.sh

use strict;
use warnings;
use Getopt::Long qw(GetOptions);
use File::Spec;

my $root = '.';
GetOptions('root=s' => \$root) or die "usage: $0 [--root <dir>]\n";

my $dir = "$root/.github/ISSUE_TEMPLATE";
opendir my $dh, $dir or do {
    print STDERR "error: cannot read '$dir': $!\n";
    exit 2;
};
my @forms = sort grep { /\.ya?ml$/ } readdir $dh;
closedir $dh;

if (!@forms) {
    print STDERR "error: no issue form in '$dir'\n";
    exit 2;
}

my $findings = 0;
sub finding {
    my ($where, $text) = @_;
    print "$where: $text\n";
    $findings++;
}

for my $form (@forms) {
    my $path = "$dir/$form";
    open my $fh, '<', $path or do {
        print STDERR "error: cannot read '$path': $!\n";
        exit 2;
    };
    local $/;
    my $text = <$fh>;
    close $fh;

    finding($form, 'has no "name:" - GitHub does not offer a form without one')
        unless $text =~ /^name:\s*\S/m;
    finding($form, 'has no "description:"')
        unless $text =~ /^description:\s*\S/m;
    finding($form, 'has no "body:"')
        unless $text =~ /^body:/m;

    # Split on the field markers; everything before the first one is the header.
    my @blocks = split /^(?=\s*- type:)/m, $text;
    shift @blocks;

    if (!@blocks) {
        finding($form, 'has no "- type:" field');
        next;
    }

    my %ids;
    for my $block (@blocks) {
        my ($type) = $block =~ /^\s*- type:\s*(\w+)/;
        next unless defined $type;

        if ($type ne 'markdown' && $block !~ /^\s+label:/m) {
            finding($form, "a '$type' field has no label - GitHub rejects the form");
        }

        if (my ($id) = $block =~ /^\s+id:\s*(\S+)/m) {
            finding($form, "id '$id' is used twice")
                if $ids{$id}++;
        }
    }

    # The one rule that is about content, not shape: the bug form has to send a
    # security report away from the public issue list.
    if ($form =~ /^bug_report\.ya?ml$/) {
        finding($form, 'no longer points at SECURITY.md - a security report would start as a public issue')
            unless $text =~ /SECURITY\.md/;
    }
}

if ($findings) {
    print STDERR "$findings finding(s)\n";
    exit 1;
}

printf "issue forms OK: %d form(s) in %s\n", scalar(@forms), $dir;
exit 0;
