# frozen_string_literal: true
# Pass the pinned upstream scripts/preload/win32_wrap.rb as the first argument.
module Graphics
  def self.update; end
end

module System
  LOG = []
  def self.is_windows?; false; end
  def self.puts(line); LOG << line; end
end

class Win32API
  def initialize(*); raise 'native unavailable'; end
  def call(*); raise 'unexpected native call'; end
end

load ARGV.fetch(0)
load File.expand_path('01_nxrpg_win32_ext.rb', __dir__)
api = Win32API.new('example.dll', 'Optional').freeze
buffer = 'private' * 500_000
2.times { raise unless api.call(buffer).zero? }
raise unless System::LOG.size == 1 && System::LOG.first.bytesize < 512
raise if System::LOG.first.include?('private')
raise unless System::LOG.first.include?('source=runtime') && System::LOG.first.include?('example:Optional')
last = Win32API.new('kernel32', 'GetLastError').freeze
raise unless last.call == 127 && Thread.new { last.call }.value.zero?
Win32API.new('kernel32', 'SetLastError').freeze.call(0)
raise unless last.call.zero?
buf = 'x' * 18
work = Win32API.new('user32', 'SystemParametersInfoA').freeze
raise unless work.call(48, 0, buf, 0) == 1 && buf.unpack('V4') == [0, 0, 1280, 720]
raise unless work.call(48, 0, 1234, 0) == 0 && last.call == 87
id = '00112233-4455-6677-8899-aabbccddeeff'
%w[UuidFromString UuidFromStringA UuidFromStringW].each do |fn|
  uuid = Win32API.new('rpcrt4', fn)
  data = fn.end_with?('W') ? id.encode('UTF-16LE').b : id
  raise unless uuid.call(data, buf) == 0 && buf.unpack1('H*') == '33221100554477668899aabbccddeeff7878'
  raise unless uuid.call('invalid', buf) == 1705
end
move = Win32API.new('kernel32', 'RtlMoveMemory')
move.call(buf, "ab\0c", 4)
raise unless buf.start_with?("ab\0c")
move.call(buf, 123, 4)
raise unless last.call == 87 && buf.start_with?("ab\0c")
zero = Win32API.new('kernel32', 'RtlZeroMemory')
zero.call(buf, 19)
raise unless last.call == 122 && buf.start_with?('ab')
zero.call(buf, 3)
raise unless buf.start_with?("\0\0\0c")
Win32API.new('kernel32', 'SetLastError').call(0)
raise unless Win32API.new('user32', 'FindWindowA').freeze.call('RGSS Player', '') == 42
# Match the frozen six-argument declarations without using any game data.
# Test the third export only as an unavailable symbol, not a guessed ABI.
%w[encrypt decrypt encryptKeys].each do |op|
  if op == 'encryptKeys'
    api = Win32API.new('WFCRYPT.DLL', op).freeze
    args = []
  else
    api = Win32API.new('wfcrypt', op, %w[p i i p p l], 'i').freeze
    args = [buffer, 0, 0, +'private-a', +'private-b', buffer.bytesize]
  end
  originals = args.map { |arg| arg.is_a?(String) ? arg.dup : arg }
  2.times do
    begin
      api.call(*args)
      raise 'unavailable Windows DLL returned a synthetic result'
    rescue LoadError => e
      raise unless last.call == 193 && e.message.include?("wfcrypt:#{op}")
      raise unless args == originals
    end
  end
end
raise unless System::LOG.grep(/unsupported wfcrypt:/).size == 3
raise unless System::LOG.grep(/exception LoadError/).size == 6
raise if System::LOG.any? { |line| line.include?('private') || line.bytesize > 1024 }
puts 'Frozen Win32 calls, redaction, error codes and upstream dispatch passed'

mb = Win32API.new('kernel32', 'MultiByteToWideChar', %w[i l p i p i], 'l').freeze
wc = Win32API.new('kernel32', 'WideCharToMultiByte', %w[i l p i p i p p], 'l').freeze
before = System::LOG.size
{ 0 => '起動失敗', 932 => '読込エラー', 936 => '错误信息', 950 => '讀取錯誤',
  54936 => '简体中文', 65001 => "中文🌙あ" }.each do |page, text|
  bytes = text.encode(NxRpgWin32Ext::PAGES.fetch(page)).b
  expected = (text + "\0").encode('UTF-16LE').b
  length = mb.call(page, 0, bytes, -1, nil, 0)
  raise unless length * 2 == expected.bytesize
  dst = "\0" * (length * 2) + '!'
  raise unless mb.call(page, 0, bytes + "\0ignored", -1, dst, length) == length && dst.b == expected + '!'
  size = wc.call(page, 0, dst, -1, nil, 0, nil, nil)
  raise unless size == bytes.bytesize + 1
  out = "\0" * size
  raise unless wc.call(page, 0, dst, -1, out, size, nil, nil) == size && out.b == bytes + "\0"
  raise unless wc.call(page, 0, dst, length - 1, nil, 0, nil, nil) == size - 1
  raise unless mb.call(page, 0, bytes, bytes.bytesize, nil, 0) == length - 1
end
buf = +'abcd'
raise unless mb.call(65001, 0, 'ab', -1, buf, 2).zero? && last.call == 122 && buf == 'abcd'
raise unless mb.call(65001, 0, 'ab', -1, buf, 3).zero? && last.call == 122 && buf == 'abcd'
raise unless mb.call(65001, 8, "\xff", 1, nil, 0).zero? && last.call == 1113
raise unless mb.call(65001, 0, "a\0b", 3, nil, 0) == 3
raise unless mb.call(0, 0, '', -1, nil, 0) == 1
raise unless mb.call(0, 0, '', 0, nil, 0).zero? && last.call == 87
raise unless wc.call(65001, 128, "\0\xd8", 1, nil, 0).zero? && last.call == 1113
raise unless wc.call(932, 0, "🌙".encode('UTF-16LE'), 2, buf, 4, '!', used = +"xxxx") == 1
raise unless used.unpack1('V') == 1 && buf == '!bcd'
raise unless System::LOG.size == before
puts 'Windows code pages, UTF-16 lengths, terminators and buffer checks passed'

box = Win32API.new('user32', 'MessageBoxA').freeze
widebox = Win32API.new('user32', 'MessageBoxW').freeze
begin
  raise ArgumentError, '中文の例外'
rescue ArgumentError => error
  error.set_backtrace(%w[first second third])
  raise unless box.call(0, '読込失敗'.encode('Windows-31J'), nil, 0) == 1
end
widebox.call(0, '中文提示'.encode('UTF-16LE'), nil, 0)
log = System::LOG.join("\n")
%w[ArgumentError 中文の例外 first second third 読込失敗 中文提示].each { |part| raise part unless log.include?(part) }
before = System::LOG.size
begin
  raise RuntimeError, 'x' * 11_000_000
rescue RuntimeError
  box.call(0, "\xff".b * 11_000_000, nil, 0)
end
lines = System::LOG.drop(before)
raise unless lines.join.bytesize < 16_384 && lines.all? { |line| line.valid_encoding? && line.bytesize < 1024 }
raise unless lines.join.include?('[truncated]')
puts 'Caught errors, message boxes, backtrace and binary size limits passed'

module System
  def self.game_title; '冒険'; end
  def self.window_title; 'Adventure'; end
end
before = System::LOG.size
find = Win32API.new('user32', 'FindWindow', 'pp', 'l').freeze
hwnd = find.call('RGSS Player', '冒険')
raise unless hwnd == 42 && find.call('other', nil).zero? && find.call(nil, 'different').zero?
raise unless Win32API.new('user32', 'FindWindowA').call(nil, '冒険'.encode('Windows-31J')) == hwnd
raise unless Win32API.new('user32', 'FindWindowW').call(0, 'Adventure'.encode('UTF-16LE')) == hwnd
raise unless Win32API.new('user32', 'IsWindow').call(hwnd) == 1
raise unless Win32API.new('user32', 'GetForegroundWindow').call == hwnd
rect = +("\0" * 16)
raise unless Win32API.new('user32', 'GetClientRect').call(hwnd, rect) == 1
raise unless rect.unpack('l4') == [0, 0, 640, 480] && System::LOG.size == before
puts 'FindWindow, A/W and upstream GetClientRect passed'

2.times { eval("Win32API.new('folder/TEST.dll', 'Draw')", binding, '031:HiddenScript', 1) }
raise unless System::LOG.grep(/declared test:Draw at script=031 source=runtime/).size == 1
raise if System::LOG.any? { |line| line.include?('HiddenScript') || line.include?('folder/') }
puts 'Runtime declarations deduplicated without script names or paths'
