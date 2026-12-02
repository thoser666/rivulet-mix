#!/usr/bin/perl
# Wraps every locale value that contains whitespace in double quotes.
#
# OBS reads plugin locale files with its ini/text-lookup parser, which ends an
# unquoted value at the first whitespace: "Master Audio Mix" came back as
# "Master" and the device-failure message as "Could". OBS' own locale files
# quote such values for the same reason.
#
# Usage: quote-locale.pl data/locale/en-US.ini [...]
use strict;
use warnings;

for my $file (@ARGV) {
	open my $in, '<:raw', $file or die "open $file: $!";
	my @lines = <$in>;
	close $in;

	open my $out, '>:raw', $file or die "write $file: $!";
	for my $line (@lines) {
		if ($line =~ /^([A-Za-z0-9_.]+=)([^\r\n]+)(\r?\n)?$/) {
			my ($key, $value, $eol) = ($1, $2, defined $3 ? $3 : '');
			if ($value =~ /\s/ && $value !~ /^".*"$/) {
				$value = "\"$value\"";
			}
			print {$out} $key . $value . $eol;
		} else {
			print {$out} $line;
		}
	}
	close $out;
}
