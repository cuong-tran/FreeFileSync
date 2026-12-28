#!/usr/bin/perl
# Run a command with a time limit (macOS has no "timeout" command, and CI installs nothing on the self-hosted Mac).
#   time-limit.pl <seconds> <command> [<argument>...]
# Exit code: the command's (128 + n if signal n ended it; 1 instead of 0 if its output could not be written), 127 if it can't be started, 124 if it ran out of time: then its process
# group is ended (SIGTERM, SIGKILL after 3 s) and a message on stderr names the command.
# - It returns after the limit plus about 5 s even if the command can't be ended (stuck in the kernel).
# - The command's output goes through temporary files and is printed when it is over: so a process that is left over never keeps
#   the caller's pipe open, which would make the caller wait for it (e.g. "$(...)", "| tee").
# - SIGTERM, SIGINT and SIGHUP end the command too (SIGKILL after 1 s), so a cancelled job leaves nothing behind and limits can be
#   nested, one inside the other: the outer one gives the inner one its 3 s to end a command that ignores SIGTERM.
# Its stdin is /dev/null.
use strict;
use warnings;
use POSIX qw(WNOHANG);
use Time::HiRes qw(time sleep);

my $limit = shift @ARGV;
if (!defined $limit || $limit !~ /^[1-9][0-9]*$/ || !@ARGV)
{
    print STDERR "usage: time-limit.pl <seconds> <command> [<argument>...]\n";
    exit 2;
}
# for messages: the program and its first argument if it is a verb ("hdiutil attach"), never a path: the logs are public
(my $name = $ARGV[0]) =~ s{.*/}{};
$name .= " $ARGV[1]" if @ARGV > 1 && $ARGV[1] =~ /^[A-Za-z][A-Za-z-]*$/;

open(my $out, '+>', undef) && open(my $err, '+>', undef) or die "time-limit.pl: no temporary file: $!\n";

my $signalled = 0;
$SIG{$_} = sub { $signalled = $signalled || { HUP => 1, INT => 2, TERM => 15 }->{$_[0]} } for qw(HUP INT TERM);

my $pid = fork();
die "time-limit.pl: fork: $!\n" if !defined $pid;
if ($pid == 0)
{
    $SIG{$_} = 'DEFAULT' for qw(HUP INT TERM);
    setpgrp(0, 0);
    open(STDIN, '<', '/dev/null');
    open(STDOUT, '>&', $out);
    open(STDERR, '>&', $err);
    { no warnings 'exec'; exec { $ARGV[0] } @ARGV; }
    print STDERR "$name: can't be started: $!\n";
    close(STDERR);
    POSIX::_exit(127);
}
setpgrp($pid, $pid); # here as well: whichever process comes first

my $status; # of waitpid(), undefined while the command runs
sub waitUntil # <time>
{
    my ($stop) = @_;
    my $pause = 0.01;
    while (!defined $status)
    {
        if (waitpid($pid, WNOHANG) == $pid) { $status = $?; last; }
        last if time() >= $stop || ($_[1] && $signalled);
        sleep($pause);
        $pause = 0.1 if ($pause *= 1.5) > 0.1;
    }
}
sub waitForGroup # <time>: until no process of the command's group is left, not only the command itself: e.g. a nested time-limit.pl
{                # below a script that SIGTERM has ended already still has to end its own command
    my ($stop) = @_;
    waitUntil($stop);
    sleep(0.05) while kill(0, -$pid) && time() < $stop;
}
my $unwritten = 0; # part of the output is lost, e.g. redirected to a file on a full disk
sub printOutput
{
    for ([$out, \*STDOUT], [$err, \*STDERR])
    {
        my ($from, $to) = @$_;
        seek($from, 0, 0);
        while (read($from, my $buf, 65536)) { print $to $buf or $unwritten = 1; }
        $to->flush() or $unwritten = 1;
    }
}
use IO::Handle;

waitUntil(time() + $limit, 1);
if (defined $status)
{
    printOutput();
    exit 1 if $unwritten && $status == 0;
    exit($status & 127 ? 128 + ($status & 127) : $status >> 8);
}

kill('TERM', -$pid);
waitForGroup(time() + ($signalled ? 1 : 3));
kill('KILL', -$pid); # also what the command left in its group
waitUntil(time() + 1);
printOutput();
print STDERR "$name: ", $signalled ? "interrupted" : "no end within the time limit of $limit s",
    defined $status ? ", ended\n" : ", and SIGKILL did not end it (process $pid)\n";
exit($signalled ? 128 + $signalled : 124);
