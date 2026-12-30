# Writes CLIPTEST.PRG, a hand-assembled TOS program that calls scrp_read and creates SCRAP.TXT in the scrap folder it is given.
# Use: perl mkcliptest.pl host/CLIPTEST.PRG; then WST_CLIPDIR=<dir> WST_HOSTDIR=host WST_AUTORUN=CLIPTEST.PRG wst_frame_dump <emutos rom> 900 out.png 1024 and look for <dir>/CLIPBRD/SCRAP.TXT.
use strict;
# Hand-assembled TOS program: appl_init, scrp_read, then Fcreate <scrapdir>SCRAP.TXT / Fwrite "HELLO FROM ATARI\r\n" / Fclose / Pterm0.
my $msg = "HELLO FROM ATARI \x84\x81\r\n";
my @c;
sub w { push @c, map { $_ & 0xFFFF } @_ }
sub l { push @c, ($_[0] >> 16) & 0xFFFF, $_[0] & 0xFFFF }
# block layout (offsets from a3): pb 0..23, control 24..33, global 34..63, intin 64..71, intout 72..87, addrin 88..103, addrout 104..119, buf 128..255, data 256..
my ($BUF,$DATA)=(128,256);
my $codeLen;  # filled after
# lea block(pc),a3 : disp patched later
w(0x47FA, 0);               # index 1 = disp
my $leaIdx = $#c;
for my $p ([24,0],[34,4],[64,8],[72,12],[88,16],[104,20]) { w(0x41EB,$p->[0]); w($p->[1]==0 ? 0x2688 : 0x2748); w($p->[1]) if $p->[1]; }
# appl_init: control[0]=10, [2]=1  (control words at a3+24..)
w(0x377C,10,24); w(0x377C,0,26); w(0x377C,1,28); w(0x377C,0,30); w(0x377C,0,32);
w(0x220B); w(0x303C,200); w(0x4E42);
# scrp_read: control = 80,0,1,1,0 ; addrin[0] = buf
w(0x377C,80,24); w(0x377C,0,26); w(0x377C,1,28); w(0x377C,1,30); w(0x377C,0,32);
w(0x41EB,$BUF); w(0x2748,88);
w(0x220B); w(0x303C,200); w(0x4E42);
# append "SCRAP.TXT": a0 = buf; find NUL
w(0x41EB,$BUF); w(0x4A18); w(0x66FC); w(0x5388);
w(0x43FA, 0); my $nameIdx=$#c;  # lea name(pc),a1
w(0x10D9); w(0x66FC);
# Fcreate(buf,0)
w(0x4267); w(0x486B,$BUF); w(0x3F3C,0x3C); w(0x4E41); w(0x508F);
w(0x3A00);                                 # move.w d0,d5
# Fwrite(handle,len,data)
w(0x486B,$DATA); w(0x2F3C); l(length $msg); w(0x3F05); w(0x3F3C,0x40); w(0x4E41); w(0x4FEF,12);
# Fclose
w(0x3F05); w(0x3F3C,0x3E); w(0x4E41); w(0x588F);
# Pterm0
w(0x4267); w(0x4E41);
# name string after code
my $codeBytes = scalar(@c)*2;
my $nameOff = $codeBytes; my $name = "SCRAP.TXT\0"; 
my $blockOff = $nameOff + length($name); $blockOff++ if $blockOff & 1;
# patch lea displacements: pc = address of the extension word
$c[$leaIdx]   = $blockOff - ($leaIdx*2);
$c[$nameIdx]  = $nameOff - ($nameIdx*2);
my $text = pack("n*", @c) . $name . ("\0" x ($blockOff - $codeBytes - length($name))) . ("\0" x $BUF) . ("\0" x 0) ;
$text .= "\0" x ($DATA - length(substr($text,$blockOff)) ) if 0;
my $block = ("\0" x $DATA) . $msg;
$text = substr($text,0,$blockOff) . $block . ("\0" x 64);
my $hdr = pack("nNNNNNNn", 0x601A, length($text), 0, 4096, 0, 0, 0, 0);
open(my $o, ">:raw", $ARGV[0]) or die; print $o $hdr, $text, pack("N",0); close $o;   # empty relocation table (a single 0 long)
