# Run with the patched mkxp-z win32_wrap.rb path as the first argument.
module Graphics
  def self.update; end
end
module System
  def self.is_windows?; false; end
  def self.puts(*); end
end
module Input
  def self.mouse_x; 31; end
  def self.mouse_y; 57; end
end
class Win32API
  def initialize(*)
    raise 'native Win32API unavailable'
  end
  def call(*)
    0
  end
end
require 'tmpdir'
require 'fileutils'
root = Dir.mktmpdir('nxrpg-win32-')
game = File.join(root, 'game')
saves = File.join(root, 'saves')
FileUtils.mkdir_p([game, saves])
ENV['NXRPG_SAVE_DIR'] = saves
require_relative '../cores/mkxp-z/preload/00_nxrpg_save_redirect'
load ARGV.fetch(0)
require_relative '../cores/mkxp-z/preload/01_nxrpg_win32_ext'
buffer = "\0" * 8
cursor = Win32API.new('user32.dll', 'GetCursorPos', 'p', 'i')
raise 'cursor handler disconnected' unless cursor.call(buffer) == 1 && buffer.unpack('ll') == [31, 57]
raise 'screen metrics' unless Win32API.new('user32', 'GetSystemMetrics').call(0) == 1280
clock = Win32API.new('kernel32', 'GetTickCount')
start = clock.call
sleep 0.02
elapsed = (Win32API.new('winmm.dll', 'timeGetTime').call - start) & 0xffff_ffff
raise 'timer' unless elapsed.between?(1, 5000)
Dir.chdir(game) do
  File.binwrite('save.ini', "[Other]\nkeep=yes\n[Main]\nname=old\n")
  original = File.binread('save.ini')
  wide = ->(s) { (s.encode('UTF-16LE') + "\0\0".b.force_encoding('UTF-16LE')).b }
  write = Win32API.new('kernel32', 'WritePrivateProfileStringW')
  raise 'wide write' unless write.call(wide.call('Main'), wide.call('name'), wide.call('你好'), wide.call('save.ini')) == 1
  raise 'game changed' unless File.binread(File.join(game, 'save.ini')) == original
  raise 'copy on write' unless File.binread(File.join(saves, 'save.ini')).include?('keep=yes')
  raise 'unsafe ini write' unless write.call(wide.call('Main'), wide.call('x'), wide.call('y'), wide.call('Game.ini')) == 0
  raise 'traversal write' unless write.call(wide.call('Main'), wide.call('x'), wide.call('y'), wide.call('../save.ini')) == 0
  read = Win32API.new('kernel32', 'GetPrivateProfileStringW')
  File.binwrite('unicode.ini', "\xff\xfe".b + "[Main]\nname=世界\n".encode('UTF-16LE').b)
  unicode_buf = "\0" * 16
  raise 'UTF-16 INI' unless read.call(wide.call('Main'), wide.call('name'), wide.call(''), unicode_buf, 8, wide.call('unicode.ini')) == 2 && unicode_buf.byteslice(0, 6) == wide.call('世界')
  buf = "x" * 12
  count = read.call(wide.call('Main'), wide.call('name'), wide.call(''), buf, 6, wide.call('save.ini'))
  raise 'wide read' unless count == 2 && buf.byteslice(0, 6) == wide.call('你好')
  buf = 'unchanged'
  raise 'zero buffer' unless read.call(wide.call('Main'), wide.call('name'), wide.call(''), buf, 0, wide.call('save.ini')) == 0 && buf == 'unchanged'
  buf = "x" * 4
  raise 'wide truncation' unless read.call(wide.call('Main'), wide.call('name'), wide.call(''), buf, 2, wide.call('save.ini')) == 1 && buf == wide.call('你')
  attr = Win32API.new('kernel32', 'GetFileAttributesW')
  raise 'file attributes' unless attr.call(wide.call('save.ini')) == 0x80 && attr.call(wide.call('.')) == 0x10 && attr.call(wide.call('missing')) == 0xffff_ffff
  timebuf = "\0" * 16
  Win32API.new('kernel32', 'GetSystemTime').call(timebuf)
  fields = timebuf.unpack('v8')
  raise 'system time' unless fields[0] == Time.now.utc.year && (1..12).cover?(fields[1]) && (1..31).cover?(fields[3])
end
# FileUtils uses File.unlink, which is still redirected when the host cwd is /.
ENV.delete('NXRPG_SAVE_DIR')
FileUtils.remove_entry(root)
puts 'RGSS Win32 compatibility passed'
