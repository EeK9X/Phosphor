extends Node2D
var t := 0.0
func _process(d):
	t += d
	queue_redraw()
func _draw():
	draw_rect(Rect2(0,0,320,180), Color(0.8,0.8,0.8))
	draw_rect(Rect2(40+fmod(t*20,200),40,20,20), Color(1,0,0))
